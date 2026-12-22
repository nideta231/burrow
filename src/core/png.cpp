#include "core/png.h"

#include <zlib.h>

#include <algorithm>
#include <cstdio>
#include <vector>

namespace burrow {
namespace {

uint32_t crcTable[256];
bool crcReady = false;

void initCrc() {
    for (uint32_t n = 0; n < 256; ++n) {
        uint32_t c = n;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crcTable[n] = c;
    }
    crcReady = true;
}

uint32_t crc(const uint8_t* data, size_t len, uint32_t c = 0xFFFFFFFFu) {
    for (size_t i = 0; i < len; ++i) c = crcTable[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return c;
}

void put32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back(x >> 24); v.push_back(x >> 16); v.push_back(x >> 8); v.push_back(x);
}

void chunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data) {
    put32(out, static_cast<uint32_t>(data.size()));
    size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    put32(out, crc(out.data() + start, out.size() - start) ^ 0xFFFFFFFFu);
}

}  // namespace

bool writePng(const std::string& path, int w, int h, const uint8_t* rgba,
              const std::vector<std::pair<std::string, std::string>>& text) {
    if (w <= 0 || h <= 0 || !rgba) return false;
    if (!crcReady) initCrc();
    std::vector<uint8_t> raw;
    raw.reserve(static_cast<size_t>(h) * (static_cast<size_t>(w) * 4 + 1));
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), rgba + static_cast<size_t>(y) * w * 4, rgba + static_cast<size_t>(y + 1) * w * 4);
    }
    uLongf bound = compressBound(static_cast<uLong>(raw.size()));
    std::vector<uint8_t> z(bound);
    if (compress2(z.data(), &bound, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK) {
        // Fallback: stored deflate blocks, like a tiny uncompressed PNG.
        z = {0x78, 0x01};
        size_t pos = 0;
        uint32_t a = 1, b = 0;
        for (uint8_t byte : raw) { a = (a + byte) % 65521; b = (b + a) % 65521; }
        do {
            size_t n = std::min<size_t>(65535, raw.size() - pos);
            bool last = pos + n == raw.size();
            z.push_back(last ? 1 : 0);
            z.push_back(n & 0xFF); z.push_back(n >> 8);
            z.push_back(~n & 0xFF); z.push_back((~n >> 8) & 0xFF);
            z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n);
            pos += n;
        } while (pos < raw.size());
        put32(z, (b << 16) | a);
    } else {
        z.resize(bound);
    }

    std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<uint8_t> ihdr;
    put32(ihdr, static_cast<uint32_t>(w)); put32(ihdr, static_cast<uint32_t>(h));
    ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});
    chunk(out, "IHDR", ihdr);
    for (auto& [k, v] : text) {  // tEXt (freedesktop thumbnails store Thumb::URI / Thumb::MTime here)
        std::vector<uint8_t> t(k.begin(), k.end());
        t.push_back(0);
        t.insert(t.end(), v.begin(), v.end());
        chunk(out, "tEXt", t);
    }
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});

    std::string tmp = path + ".part";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    ok = std::fclose(f) == 0 && ok;
    return ok && std::rename(tmp.c_str(), path.c_str()) == 0;
}

}  // namespace burrow
