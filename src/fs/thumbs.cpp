#include "fs/thumbs.h"

#include <malloc.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "core/png.h"
#include "fs/fmt.h"
#include "fs/launch.h"
#include "gfx/gl_api.h"
#include "index/engine.h"
#include "ui/theme.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include "stb_image.h"

namespace app {

// ---- MD5 (RFC 1321), only used for thumbnail file names ----
std::string md5Hex(const std::string& msg) {
    static const uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8,
        0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340,
        0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87,
        0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c,
        0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039,
        0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92,
        0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb,
        0xeb86d391};
    static const int R[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,
                              14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                              4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    uint32_t h0 = 0x67452301, h1 = 0xefcdab89, h2 = 0x98badcfe, h3 = 0x10325476;
    std::vector<uint8_t> m(msg.begin(), msg.end());
    uint64_t bits = uint64_t(msg.size()) * 8;
    m.push_back(0x80);
    while (m.size() % 64 != 56) m.push_back(0);
    for (int i = 0; i < 8; ++i) m.push_back(uint8_t(bits >> (8 * i)));
    for (size_t off = 0; off < m.size(); off += 64) {
        uint32_t w[16];
        for (int i = 0; i < 16; ++i)
            w[i] = uint32_t(m[off + i * 4]) | uint32_t(m[off + i * 4 + 1]) << 8 | uint32_t(m[off + i * 4 + 2]) << 16 |
                   uint32_t(m[off + i * 4 + 3]) << 24;
        uint32_t a = h0, b = h1, c = h2, d = h3;
        for (int i = 0; i < 64; ++i) {
            uint32_t f;
            int g;
            if (i < 16) { f = (b & c) | (~b & d); g = i; }
            else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) % 16; }
            else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) % 16; }
            else { f = c ^ (b | ~d); g = (7 * i) % 16; }
            uint32_t tmp = d;
            d = c;
            c = b;
            uint32_t x = a + f + K[i] + w[g];
            b = b + ((x << R[i]) | (x >> (32 - R[i])));
            a = tmp;
        }
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
    }
    char out[33];
    uint32_t hs[4] = {h0, h1, h2, h3};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) std::snprintf(out + i * 8 + j * 2, 3, "%02x", (hs[i] >> (8 * j)) & 255);
    return out;
}

namespace {

enum class Src { Image, Video, Pdf, ImageViaFfmpeg, None };

Src sourceFor(const std::string& name) {
    std::string e = burrow::fs::extensionOf(name);
    for (const char* x : {"png", "jpg", "jpeg", "bmp", "gif", "tga", "psd", "pnm", "ppm", "pgm"})
        if (e == x) return Src::Image;
    for (const char* x : {"webp", "avif", "heic", "heif", "tif", "tiff", "jxl", "ico"})
        if (e == x) return Src::ImageViaFfmpeg;
    for (const char* x : {"mp4", "mkv", "webm", "avi", "mov", "wmv", "flv", "m4v", "mpg", "mpeg", "3gp", "ts", "ogv"})
        if (e == x) return Src::Video;
    if (e == "pdf") return Src::Pdf;
    return Src::None;
}

std::string thumbDir(bool large) {
    const char* x = std::getenv("XDG_CACHE_HOME");
    std::string base = (x && *x) ? std::string(x) : burrow::homeDir() + "/.cache";
    std::string d = base + "/thumbnails/" + (large ? "large" : "normal");
    std::string cur;
    for (size_t i = 0; i < d.size(); ++i) {
        cur.push_back(d[i]);
        if (d[i] == '/' && i > 0) mkdir(cur.c_str(), 0700);
    }
    mkdir(d.c_str(), 0700);
    return d;
}

// Box filter down to fit `target` (keeps aspect). Input/output RGBA.
void downscale(const uint8_t* src, int w, int h, int target, std::vector<uint8_t>& out, int& ow, int& oh) {
    float s = std::min(1.0f, float(target) / float(std::max(w, h)));
    ow = std::max(1, int(std::lround(w * s)));
    oh = std::max(1, int(std::lround(h * s)));
    out.assign(size_t(ow) * oh * 4, 0);
    for (int y = 0; y < oh; ++y) {
        int y0 = y * h / oh, y1 = std::max(y0 + 1, (y + 1) * h / oh);
        for (int x = 0; x < ow; ++x) {
            int x0 = x * w / ow, x1 = std::max(x0 + 1, (x + 1) * w / ow);
            uint32_t acc[4] = {0, 0, 0, 0};
            int n = 0;
            for (int yy = y0; yy < y1; yy += std::max(1, (y1 - y0) / 4))
                for (int xx = x0; xx < x1; xx += std::max(1, (x1 - x0) / 4)) {
                    const uint8_t* p = src + (size_t(yy) * w + xx) * 4;
                    for (int c = 0; c < 4; ++c) acc[c] += p[c];
                    ++n;
                }
            uint8_t* o = out.data() + (size_t(y) * ow + x) * 4;
            for (int c = 0; c < 4; ++c) o[c] = uint8_t(acc[c] / std::max(1, n));
        }
    }
}

bool loadPng(const std::string& file, std::vector<uint8_t>& rgba, int& w, int& h) {
    int n = 0;
    unsigned char* px = stbi_load(file.c_str(), &w, &h, &n, 4);
    if (!px) return false;
    rgba.assign(px, px + size_t(w) * h * 4);
    stbi_image_free(px);
    return true;
}

}  // namespace

bool thumbnailable(const std::string& name) { return sourceFor(name) != Src::None; }

Thumbs::~Thumbs() { stop(); }

void Thumbs::start(std::function<void()> wake) {
    wake_ = std::move(wake);
    stop_ = false;
    for (int i = 0; i < 2; ++i) threads_.emplace_back([this] { worker(); });
}

void Thumbs::stop() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stop_ = true;
    }
    cv_.notify_all();
    for (auto& t : threads_)
        if (t.joinable()) t.join();
    threads_.clear();
    for (auto& [k, e] : cache_)
        if (e.tex) burrow::gl.DeleteTextures(1, &e.tex);
    cache_.clear();
}

ImTextureID Thumbs::get(const std::string& path, int64_t mtime, uint64_t size, bool large, float* aspect) {
    std::string key = path + (large ? "|L|" : "|N|") + std::to_string(mtime);
    auto it = cache_.find(key);
    if (it != cache_.end()) {
        it->second.used = double(frame_);
        if (it->second.tex) {
            if (aspect) *aspect = float(it->second.w) / float(std::max(1, it->second.h));
            return ImTextureID(intptr_t(it->second.tex));
        }
        return 0;
    }
    Entry e;
    e.pending = true;
    e.used = double(frame_);
    cache_[key] = e;
    {
        std::lock_guard<std::mutex> lk(mu_);
        queue_.push_front({key, path, mtime, size, large});  // newest first: what is on screen now
        if (queue_.size() > 400) queue_.pop_back();
    }
    cv_.notify_one();
    return 0;
}

void Thumbs::forgetQueue() {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& r : queue_) cache_.erase(r.key);
    queue_.clear();
}

void Thumbs::uploadPending() {
    ++frame_;
    std::vector<Done> done;
    {
        std::lock_guard<std::mutex> lk(mu_);
        done.swap(done_);
    }
    for (Done& d : done) {
        auto it = cache_.find(d.key);
        if (it == cache_.end()) continue;
        Entry& e = it->second;
        e.pending = false;
        if (d.rgba.empty()) {
            e.failed = true;
            continue;
        }
        unsigned tex = 0;
        burrow::gl.GenTextures(1, &tex);
        burrow::gl.BindTexture(GL_TEXTURE_2D, tex);
        burrow::gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        burrow::gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        burrow::gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        burrow::gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        burrow::gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
        burrow::gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, d.w, d.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, d.rgba.data());
        e.tex = tex;
        e.w = d.w;
        e.h = d.h;
        ui::keepAnimating();
    }
}

void Thumbs::trim() {
    const size_t cap = 240;
    if (cache_.size() <= cap) return;
    std::vector<std::pair<double, std::string>> order;
    for (auto& [k, e] : cache_)
        if (!e.pending) order.emplace_back(e.used, k);
    std::sort(order.begin(), order.end());
    size_t drop = cache_.size() - cap;
    for (size_t i = 0; i < order.size() && i < drop; ++i) {
        auto it = cache_.find(order[i].second);
        if (it->second.used >= double(frame_) - 2) break;  // still on screen
        if (it->second.tex) burrow::gl.DeleteTextures(1, &it->second.tex);
        cache_.erase(it);
    }
}

void Thumbs::worker() {
    for (;;) {
        Req r;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [&] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            r = std::move(queue_.front());
            queue_.pop_front();
        }
        Done d;
        d.key = r.key;
        produce(r, d);
        {
            std::lock_guard<std::mutex> lk(mu_);
            done_.push_back(std::move(d));
        }
        if (wake_) wake_();
    }
}

bool Thumbs::produce(const Req& r, Done& out) {
    int target = r.large ? 256 : 128;
    std::string uri = burrow::fs::toFileUri(r.path);
    std::string cached = thumbDir(r.large) + "/" + md5Hex(uri) + ".png";
    struct stat cs;
    if (stat(cached.c_str(), &cs) == 0 && int64_t(cs.st_mtime) >= r.mtime && cs.st_size > 0) {
        if (loadPng(cached, out.rgba, out.w, out.h)) return true;
    }
    Src src = sourceFor(r.path);
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    bool ok = false;
    std::string tmp = burrow::cacheDir() + "/thumb-" + std::to_string(getpid()) + "-" +
                      std::to_string(std::hash<std::string>()(r.key)) + ".png";
    std::string log;
    if (src == Src::Image) {
        int iw = 0, ih = 0, n = 0;
        // Never decode huge images in-process (a 50 MP photo is 200 MB of pixels).
        if (r.size < (120ull << 20) && stbi_info(r.path.c_str(), &iw, &ih, &n) && int64_t(iw) * ih <= 24'000'000) {
            unsigned char* px = stbi_load(r.path.c_str(), &w, &h, &n, 4);
            if (px) {
                downscale(px, w, h, target, rgba, w, h);
                stbi_image_free(px);
                ok = true;
                if (int64_t(iw) * ih > 4'000'000) malloc_trim(0);
            }
        } else {
            src = Src::ImageViaFfmpeg;
        }
    }
    if (!ok && (src == Src::ImageViaFfmpeg || src == Src::Video)) {
        std::string scale = "scale='if(gt(iw,ih)," + std::to_string(target) + ",-2)':'if(gt(iw,ih),-2," + std::to_string(target) + ")'";
        if (src == Src::Video && burrow::fs::haveProgram("ffmpegthumbnailer"))
            ok = burrow::fs::runCapture({"ffmpegthumbnailer", "-i", r.path, "-o", tmp, "-s", std::to_string(target), "-c", "png"}, log) == 0;
        else if (burrow::fs::haveProgram("ffmpeg")) {
            std::vector<std::string> a = {"ffmpeg", "-v", "error", "-y"};
            if (src == Src::Video) a.insert(a.end(), {"-ss", "3"});
            a.insert(a.end(), {"-i", r.path, "-frames:v", "1", "-vf", scale, tmp});
            ok = burrow::fs::runCapture(a, log) == 0;
            if (!ok && src == Src::Video) ok = burrow::fs::runCapture({"ffmpeg", "-v", "error", "-y", "-i", r.path, "-frames:v", "1", "-vf", scale, tmp}, log) == 0;
        }
        ok = ok && loadPng(tmp, rgba, w, h);
        unlink(tmp.c_str());
    } else if (!ok && src == Src::Pdf && burrow::fs::haveProgram("pdftoppm")) {
        std::string stem = tmp.substr(0, tmp.size() - 4);
        ok = burrow::fs::runCapture({"pdftoppm", "-png", "-singlefile", "-f", "1", "-l", "1", "-scale-to", std::to_string(target), r.path, stem}, log) == 0;
        ok = ok && loadPng(tmp, rgba, w, h);
        unlink(tmp.c_str());
    }
    if (!ok || rgba.empty()) return false;
    if (std::max(w, h) > target) {
        std::vector<uint8_t> small;
        downscale(rgba.data(), w, h, target, small, w, h);
        rgba.swap(small);
    }
    // Share it: same cache Dolphin, Nautilus, Thunar and GTK file choosers read.
    burrow::writePng(cached, w, h, rgba.data(),
                     {{"Thumb::URI", uri}, {"Thumb::MTime", std::to_string(r.mtime)}, {"Software", "Burrow"}});
    out.rgba = std::move(rgba);
    out.w = w;
    out.h = h;
    return true;
}

}  // namespace app
