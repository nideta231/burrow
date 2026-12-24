#include "fs/du.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <unordered_map>
#include <unordered_set>

namespace burrow::fs {

namespace {

double monoNow() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string lowerExt(const char* name) {
    const char* dot = std::strrchr(name, '.');
    if (!dot || dot == name || dot[1] == 0) return "";
    size_t n = std::strlen(dot + 1);
    if (n > 12) return "";  // not an extension, just a dotted name
    std::string e(dot + 1, n);
    for (char& c : e) c = char(std::tolower((unsigned char)c));
    return e;
}

// Pseudo file systems never hold user data; skipped even when crossing mounts.
bool pseudoPath(const std::string& p) {
    for (const char* s : {"/proc", "/sys", "/dev", "/run"})
        if (p == s) return true;
    return false;
}

struct InodeKey {
    uint64_t dev, ino;
    bool operator==(const InodeKey& o) const { return dev == o.dev && ino == o.ino; }
};
struct InodeHash {
    size_t operator()(const InodeKey& k) const { return std::hash<uint64_t>()(k.ino * 1000003u ^ k.dev); }
};

}  // namespace

// ---- tree ----

uint32_t DuTree::addName(const char* s, size_t len) {
    const uint32_t kBlock = 1u << 20;
    len = std::min<size_t>(len, 4095);
    if (nameChunks.empty() || nameUsed + len + 1 > kBlock) {
        nameChunks.emplace_back(new char[kBlock]);
        nameUsed = 0;
    }
    uint32_t off = uint32_t(nameChunks.size() - 1) << 20 | nameUsed;
    char* p = nameChunks.back().get() + nameUsed;
    std::memcpy(p, s, len);
    p[len] = 0;
    nameUsed += uint32_t(len + 1);
    return off;
}

std::string DuTree::path(uint32_t n) const {
    if (n == 0) return rootPath;
    std::vector<uint32_t> chain;
    for (uint32_t c = n; c != 0 && c != kNoNode; c = nodes[c].parent) chain.push_back(c);
    std::string p = rootPath;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        if (p.empty() || p.back() != '/') p.push_back('/');
        p += name(*it);
    }
    return p;
}

int DuTree::depth(uint32_t n) const {
    int d = 0;
    for (uint32_t c = n; c != 0 && c != kNoNode; c = nodes[c].parent) ++d;
    return d;
}

uint32_t DuTree::find(const std::string& p) const {
    if (nodes.empty()) return kNoNode;
    if (p == rootPath) return 0;
    std::string base = rootPath == "/" ? "/" : rootPath + "/";
    if (p.compare(0, base.size(), base) != 0) return kNoNode;
    uint32_t cur = 0;
    size_t i = base.size();
    while (i < p.size()) {
        size_t j = p.find('/', i);
        if (j == std::string::npos) j = p.size();
        std::string part = p.substr(i, j - i);
        uint32_t next = kNoNode;
        for (uint32_t k = 0; k < nodes[cur].childCount; ++k) {
            uint32_t c = child(cur, k);
            if (part == name(c)) {
                next = c;
                break;
            }
        }
        if (next == kNoNode) return kNoNode;
        cur = next;
        i = j + 1;
    }
    return cur;
}

void DuTree::remove(uint32_t n) {
    if (n == 0 || n >= nodes.size() || nodes[n].removed) return;
    DuNode& d = nodes[n];
    // Per-type totals lose every file of the subtree.
    std::vector<uint32_t> stack = {n};
    while (!stack.empty()) {
        uint32_t c = stack.back();
        stack.pop_back();
        const DuNode& cn = nodes[c];
        if (!cn.dir && cn.ext < exts.size()) {
            exts[cn.ext].bytes -= std::min(exts[cn.ext].bytes, cn.size);
            if (exts[cn.ext].files) --exts[cn.ext].files;
        }
        for (uint32_t k = 0; k < cn.childCount; ++k) stack.push_back(child(c, k));
    }
    uint32_t folders = d.folders + (d.dir ? 1 : 0);
    for (uint32_t p = d.parent; p != kNoNode; p = nodes[p].parent) {
        nodes[p].size -= std::min(nodes[p].size, d.size);
        nodes[p].files -= std::min(nodes[p].files, d.files);
        nodes[p].folders -= std::min(nodes[p].folders, folders);
    }
    // Out of the parent's child list (keeps the biggest-first order of the rest).
    DuNode& par = nodes[d.parent];
    auto b = order.begin() + par.firstChild, e = b + par.childCount;
    auto it = std::find(b, e, n);
    if (it != e) {
        std::rotate(it, it + 1, e);
        --par.childCount;
    }
    // Siblings may have to move up now that the parent's sizes changed: re-sort the parent's ancestors' lists.
    for (uint32_t p = d.parent; p != kNoNode; p = nodes[p].parent) {
        uint32_t gp = nodes[p].parent;
        if (gp == kNoNode) break;
        auto gb = order.begin() + nodes[gp].firstChild, ge = gb + nodes[gp].childCount;
        std::stable_sort(gb, ge, [&](uint32_t x, uint32_t y) { return nodes[x].size > nodes[y].size; });
    }
    // (exts keep their order so node ext indices stay valid; the list is re-sorted for display.)
    d.removed = 1;
}

// ---- scan ----

struct DuWorker {
    DuScan* scan;
    DuOptions opt;
    uint64_t rootDev = 0;
    std::mutex mu;
    std::condition_variable cv;
    std::deque<std::pair<uint32_t, std::string>> queue;
    int busy = 0;
    std::unordered_map<std::string, uint16_t> extIds;
    std::vector<std::string> extNames;
    std::mutex inoMu;
    std::unordered_set<InodeKey, InodeHash> seen;  // hard links counted once

    struct Entry {
        std::string name;
        bool dir, link;
        uint64_t size;
        int64_t mtime;
        bool cross;  // a folder on another file system
    };

    uint16_t extId(const std::string& e) {
        auto it = extIds.find(e);
        if (it != extIds.end()) return it->second;
        if (extNames.size() >= 65000) return 0;
        uint16_t id = uint16_t(extNames.size());
        extNames.push_back(e);
        extIds.emplace(e, id);
        return id;
    }

    void readFolder(uint32_t node, const std::string& path, std::vector<Entry>& out, bool& failed) {
        out.clear();
        failed = false;
        int fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) {
            failed = true;
            return;
        }
        DIR* d = fdopendir(fd);
        if (!d) {
            ::close(fd);
            failed = true;
            return;
        }
        while (dirent* de = readdir(d)) {
            const char* nm = de->d_name;
            if (nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0))) continue;
            struct stat st;
            if (fstatat(fd, nm, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
            Entry e;
            e.name = nm;
            e.link = S_ISLNK(st.st_mode);
            e.dir = S_ISDIR(st.st_mode);
            e.mtime = st.st_mtime > 0 ? int64_t(st.st_mtime) : 0;
            e.cross = e.dir && uint64_t(st.st_dev) != rootDev;
            e.size = e.dir ? 0 : uint64_t(st.st_size);
            if (!e.dir && st.st_nlink > 1) {
                std::lock_guard<std::mutex> lk(inoMu);
                if (!seen.insert({uint64_t(st.st_dev), uint64_t(st.st_ino)}).second) e.size = 0;
            }
            out.push_back(std::move(e));
        }
        closedir(d);
        (void)node;
    }

    void work() {
        std::vector<Entry> entries;
        for (;;) {
            std::pair<uint32_t, std::string> item;
            {
                std::unique_lock<std::mutex> lk(mu);
                cv.wait(lk, [&] { return !queue.empty() || busy == 0 || scan->cancelled; });
                if (scan->cancelled || (queue.empty() && busy == 0)) {
                    cv.notify_all();
                    return;
                }
                item = std::move(queue.front());
                queue.pop_front();
                ++busy;
            }
            {
                std::lock_guard<std::mutex> lk(scan->curMu_);
                scan->current_ = item.second;
            }
            bool failed = false;
            readFolder(item.first, item.second, entries, failed);
            {
                std::lock_guard<std::mutex> lk(mu);
                DuTree& t = scan->tree;
                if (failed) {
                    t.nodes[item.first].error = 1;
                    ++t.errors;
                }
                for (Entry& e : entries) {
                    DuNode n;
                    n.parent = item.first;
                    n.nameOff = t.addName(e.name.data(), e.name.size());
                    n.dir = e.dir;
                    n.link = e.link;
                    n.size = e.size;
                    n.mtime = uint32_t(std::min<int64_t>(e.mtime, 0xFFFFFFFFll));
                    n.files = e.dir ? 0 : 1;
                    n.ext = e.dir ? 0 : extId(lowerExt(e.name.c_str()));
                    uint32_t id = uint32_t(t.nodes.size());
                    t.nodes.push_back(n);
                    if (e.dir) {
                        scan->folders++;
                        std::string child = item.second == "/" ? "/" + e.name : item.second + "/" + e.name;
                        if ((!e.cross || !opt.oneFileSystem) && !pseudoPath(child)) queue.emplace_back(id, std::move(child));
                    } else {
                        scan->files++;
                        scan->bytes += e.size;
                    }
                }
                --busy;
            }
            cv.notify_all();
        }
    }
};

std::shared_ptr<DuScan> DuScan::start(const std::string& root, const DuOptions& o) {
    auto s = std::make_shared<DuScan>();
    s->startedAt = monoNow();
    s->thread_ = std::thread([p = s.get(), root, o] { p->run(root, o); });
    return s;
}

DuScan::~DuScan() {
    cancel();
    if (thread_.joinable()) thread_.join();
}

void DuScan::cancel() { cancelled = true; }

void DuScan::wait() {
    if (thread_.joinable()) thread_.join();
}

std::string DuScan::current() const {
    std::lock_guard<std::mutex> lk(curMu_);
    return current_;
}

void DuScan::run(std::string root, DuOptions o) {
    while (root.size() > 1 && root.back() == '/') root.pop_back();
    tree.rootPath = root;
    struct stat st;
    if (stat(root.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
        error = "Can't open " + root + ": " + std::strerror(errno);
        seconds = monoNow() - startedAt;
        done = true;
        return;
    }
    DuWorker w;
    w.scan = this;
    w.opt = o;
    w.rootDev = uint64_t(st.st_dev);
    w.extId("");
    DuNode r;
    r.dir = 1;
    r.mtime = uint32_t(std::max<int64_t>(0, int64_t(st.st_mtime)));
    std::string rn = root == "/" ? "/" : root.substr(root.rfind('/') + 1);
    r.nameOff = tree.addName(rn.data(), rn.size());
    tree.nodes.push_back(r);
    w.queue.emplace_back(0, root);
    int n = o.threads > 0 ? o.threads : int(std::min(8u, std::max(2u, std::thread::hardware_concurrency())));
    std::vector<std::thread> pool;
    for (int i = 0; i < n; ++i) pool.emplace_back([&w] { w.work(); });
    for (auto& th : pool) th.join();

    // Roll sizes up: every child was added after its parent, so one backward pass is enough.
    auto& nodes = tree.nodes;
    for (size_t i = nodes.size(); i-- > 1;) {
        DuNode& c = nodes[i];
        DuNode& p = nodes[c.parent];
        p.size += c.size;
        p.files += c.files;
        p.folders += c.folders + (c.dir ? 1 : 0);
        p.mtime = std::max(p.mtime, c.mtime);
        p.childCount++;
    }
    // Child lists, contiguous per folder, biggest first.
    uint32_t pos = 0;
    for (auto& nd : nodes) {
        nd.firstChild = pos;
        pos += nd.childCount;
        nd.childCount = 0;
    }
    tree.order.assign(pos, 0);
    for (uint32_t i = 1; i < nodes.size(); ++i) {
        DuNode& p = nodes[nodes[i].parent];
        tree.order[p.firstChild + p.childCount++] = i;
    }
    for (auto& nd : nodes) {
        auto b = tree.order.begin() + nd.firstChild;
        std::sort(b, b + nd.childCount, [&](uint32_t x, uint32_t y) {
            if (nodes[x].size != nodes[y].size) return nodes[x].size > nodes[y].size;
            return std::strcmp(tree.name(x), tree.name(y)) < 0;
        });
    }
    // Space per file type, biggest first; node ext indices remapped to that order.
    std::vector<DuExt> ex(w.extNames.size());
    for (size_t i = 0; i < ex.size(); ++i) ex[i].ext = w.extNames[i];
    for (auto& nd : nodes)
        if (!nd.dir) {
            ex[nd.ext].bytes += nd.size;
            ex[nd.ext].files++;
        }
    std::vector<uint16_t> rank(ex.size());
    std::vector<uint16_t> idx(ex.size());
    for (size_t i = 0; i < idx.size(); ++i) idx[i] = uint16_t(i);
    std::stable_sort(idx.begin(), idx.end(), [&](uint16_t x, uint16_t y) {
        if (ex[x].bytes != ex[y].bytes) return ex[x].bytes > ex[y].bytes;
        return ex[x].files > ex[y].files;  // types without files sort last, so the kept ones are a prefix
    });
    tree.exts.clear();
    for (size_t i = 0; i < idx.size(); ++i) {
        rank[idx[i]] = uint16_t(i);
        if (ex[idx[i]].files) tree.exts.push_back(ex[idx[i]]);
    }
    // Types with no files were dropped from the list: ranks of the kept ones are their positions.
    for (auto& nd : nodes)
        if (!nd.dir) nd.ext = rank[nd.ext];
    seconds = monoNow() - startedAt;
    done = true;
}

// ---- treemap ----

std::vector<Box> squarify(const std::vector<double>& sizes, Box box) {
    std::vector<Box> out(sizes.size());
    double total = 0;
    for (double s : sizes) total += s;
    if (sizes.empty() || total <= 0) return out;
    double W = box.x1 - box.x0, H = box.y1 - box.y0;
    double scale = W * H / total;  // area per unit of size
    size_t i = 0;
    Box b = box;
    while (i < sizes.size()) {
        double bw = b.x1 - b.x0, bh = b.y1 - b.y0;
        bool vertical = bw >= bh;  // lay the row as a column on the left when the box is wide
        double side = vertical ? bh : bw;
        if (side <= 0) side = 1e-9;
        // Grow the row while the worst aspect ratio improves.
        size_t j = i;
        double sum = 0, best = 1e300;
        double rmax = 0, rmin = 1e300;
        while (j < sizes.size()) {
            double a = sizes[j] * scale;
            double nsum = sum + a, nmax = std::max(rmax, a), nmin = std::min(rmin, a);
            double s2 = side * side;
            double worst = std::max(s2 * nmax / (nsum * nsum), (nsum * nsum) / (s2 * std::max(nmin, 1e-300)));
            if (j > i && worst > best) break;
            best = worst;
            sum = nsum;
            rmax = nmax;
            rmin = nmin;
            ++j;
        }
        bool last = j >= sizes.size();
        double thick = sum / side;  // row thickness
        if (last) thick = vertical ? bw : bh;
        double off = vertical ? b.y0 : b.x0;
        for (size_t k = i; k < j; ++k) {
            double len = sizes[k] * scale / std::max(thick, 1e-300);
            double end = (k + 1 == j) ? (vertical ? b.y1 : b.x1) : off + len;  // no float gap at the row end
            if (vertical) out[k] = {b.x0, off, b.x0 + thick, end};
            else out[k] = {off, b.y0, end, b.y0 + thick};
            off = end;
        }
        if (vertical) b.x0 += thick;
        else b.y0 += thick;
        i = j;
    }
    return out;
}

namespace {

constexpr double kCushionH = 0.38, kCushionF = 0.91;  // WinDirStat's default height and scale factor

void addRidge(double x0, double x1, double h, float& s1, float& s2) {
    double w = x1 - x0;
    if (w <= 0) return;
    s1 += float(4 * h * (x1 + x0) / w);
    s2 -= float(4 * h / w);
}

void layoutRec(const DuTree& t, uint32_t node, Box b, int depth, double h, const float* sp, float minPx,
               std::vector<TreemapRect>& out) {
    TreemapRect r;
    r.node = node;
    r.x0 = float(b.x0);
    r.y0 = float(b.y0);
    r.x1 = float(b.x1);
    r.y1 = float(b.y1);
    std::memcpy(r.s, sp, sizeof r.s);
    addRidge(b.x0, b.x1, h, r.s[0], r.s[1]);
    addRidge(b.y0, b.y1, h, r.s[2], r.s[3]);
    r.depth = uint16_t(std::min(depth, 65535));
    out.push_back(r);
    const DuNode& n = t.nodes[node];
    if (!n.dir || n.childCount == 0 || n.size == 0) return;
    if (b.x1 - b.x0 < minPx || b.y1 - b.y0 < minPx) return;
    // Children too small to see (< 1/4 px) are left out; their share stays the parent's colour.
    double area = (b.x1 - b.x0) * (b.y1 - b.y0);
    double perByte = area / double(n.size);
    std::vector<double> sizes;
    std::vector<uint32_t> kids;
    uint64_t shown = 0;
    for (uint32_t k = 0; k < n.childCount; ++k) {
        uint32_t c = t.child(node, k);
        const DuNode& cn = t.nodes[c];
        if (cn.removed || cn.size == 0) continue;
        if (double(cn.size) * perByte < 0.25) break;  // sorted biggest first: the rest are smaller still
        sizes.push_back(double(cn.size));
        kids.push_back(c);
        shown += cn.size;
    }
    uint64_t rest = n.size > shown ? n.size - shown : 0;
    if (rest > 0 && double(rest) * perByte >= 0.25) {
        sizes.push_back(double(rest));
        kids.push_back(node);  // "smaller items": drawn as a leaf in the folder's own colour
    }
    if (sizes.empty()) return;
    // squarify wants biggest first; the rest block may be out of order.
    std::vector<size_t> ord(sizes.size());
    for (size_t i = 0; i < ord.size(); ++i) ord[i] = i;
    std::stable_sort(ord.begin(), ord.end(), [&](size_t x, size_t y) { return sizes[x] > sizes[y]; });
    std::vector<double> sorted(sizes.size());
    for (size_t i = 0; i < ord.size(); ++i) sorted[i] = sizes[ord[i]];
    std::vector<Box> boxes = squarify(sorted, b);
    for (size_t i = 0; i < ord.size(); ++i) {
        uint32_t c = kids[ord[i]];
        if (c == node) {
            TreemapRect rr;
            rr.node = node;
            rr.x0 = float(boxes[i].x0);
            rr.y0 = float(boxes[i].y0);
            rr.x1 = float(boxes[i].x1);
            rr.y1 = float(boxes[i].y1);
            std::memcpy(rr.s, r.s, sizeof rr.s);
            addRidge(boxes[i].x0, boxes[i].x1, h * kCushionF, rr.s[0], rr.s[1]);
            addRidge(boxes[i].y0, boxes[i].y1, h * kCushionF, rr.s[2], rr.s[3]);
            rr.depth = uint16_t(std::min(depth + 1, 65535));
            out.push_back(rr);
        } else {
            layoutRec(t, c, boxes[i], depth + 1, h * kCushionF, r.s, minPx, out);
        }
    }
}

}  // namespace

std::vector<TreemapRect> layoutTreemap(const DuTree& t, uint32_t root, float x0, float y0, float x1, float y1, float minPx) {
    std::vector<TreemapRect> out;
    if (root >= t.nodes.size() || x1 <= x0 || y1 <= y0) return out;
    float s0[4] = {0, 0, 0, 0};
    layoutRec(t, root, {x0, y0, x1, y1}, 0, kCushionH, s0, minPx, out);
    return out;
}

void renderCushions(const DuTree& t, const std::vector<TreemapRect>& rects, int w, int h, uint8_t* rgba,
                    uint32_t (*colorOf)(const DuTree&, uint32_t, void*), void* user, uint32_t bg) {
    for (int i = 0; i < w * h; ++i) {
        rgba[i * 4 + 0] = uint8_t(bg >> 16);
        rgba[i * 4 + 1] = uint8_t(bg >> 8);
        rgba[i * 4 + 2] = uint8_t(bg);
        rgba[i * 4 + 3] = 255;
    }
    // Light from the top left, as in WinDirStat (-1, -1, 10), normalised.
    const double L = std::sqrt(1.0 + 1.0 + 100.0);
    const double lx = -1.0 / L, ly = -1.0 / L, lz = 10.0 / L;
    const double Ia = 0.24, Is = 1.0 - Ia;  // a little more ambient light than WinDirStat: edges stay readable
    for (size_t k = 0; k < rects.size(); ++k) {
        const TreemapRect& r = rects[k];
        // Leaves only: a rect is a leaf when the next rect is not inside it (children follow their parent).
        bool leaf = k + 1 >= rects.size() || rects[k + 1].depth <= r.depth;
        if (!leaf) continue;
        int px0 = std::max(0, int(std::ceil(r.x0 - 0.5f))), px1 = std::min(w, int(std::ceil(r.x1 - 0.5f)));
        int py0 = std::max(0, int(std::ceil(r.y0 - 0.5f))), py1 = std::min(h, int(std::ceil(r.y1 - 0.5f)));
        if (px1 <= px0 || py1 <= py0) continue;
        uint32_t c = colorOf(t, r.node, user);
        double cr = double((c >> 16) & 255), cg = double((c >> 8) & 255), cb = double(c & 255);
        for (int y = py0; y < py1; ++y) {
            double ny = -(2.0 * r.s[3] * (y + 0.5) + r.s[2]);
            uint8_t* row = rgba + (size_t(y) * size_t(w) + size_t(px0)) * 4;
            for (int x = px0; x < px1; ++x, row += 4) {
                double nx = -(2.0 * r.s[1] * (x + 0.5) + r.s[0]);
                double cosa = (nx * lx + ny * ly + lz) / std::sqrt(nx * nx + ny * ny + 1.0);
                double li = Ia + Is * std::max(0.0, cosa);
                li *= 1.12;
                row[0] = uint8_t(std::min(255.0, cr * li));
                row[1] = uint8_t(std::min(255.0, cg * li));
                row[2] = uint8_t(std::min(255.0, cb * li));
                row[3] = 255;
            }
        }
    }
}

}  // namespace burrow::fs
