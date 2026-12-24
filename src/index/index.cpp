#include "index/index.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace burrow {

uint64_t dirKey(uint32_t parent, std::string_view name) {
    // FNV-1a over the name, mixed with the parent id.
    uint64_t h = 1469598103934665603ull ^ (uint64_t(parent) * 0x9E3779B97F4A7C15ull);
    for (unsigned char c : name) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

uint32_t Index::add(std::string_view n, uint32_t par, uint64_t sz, uint32_t mt, uint8_t fl) {
    uint32_t id = uint32_t(nameOff.size());
    nameOff.push_back(uint32_t(names.size()));
    names.insert(names.end(), n.begin(), n.end());
    names.push_back('\0');
    parent.push_back(par);
    size.push_back(0);
    setSize(id, sz);
    mtime.push_back(mt);
    flags.push_back(fl);
    if (fl & kFlagDir) dirMap[dirKey(par, n)] = id;
    return id;
}

void Index::noteDir(uint32_t id) { dirMap[dirKey(parent[id], name(id))] = id; }

void Index::kill(uint32_t id) {
    if (flags[id] & kFlagDead) return;
    flags[id] |= kFlagDead;
    ++dead;
    if (flags[id] & kFlagDir) {
        auto it = dirMap.find(dirKey(parent[id], name(id)));
        if (it != dirMap.end() && it->second == id) dirMap.erase(it);
    }
}

void Index::killTree(uint32_t root) { killTrees({root}); }

void Index::killTrees(const std::vector<uint32_t>& rootsToKill) {
    // Children always have larger ids than their folder (append-only), so one forward pass
    // that marks every entry whose parent is already dead removes every subtree at once.
    if (rootsToKill.empty()) return;
    uint32_t first = kNone;
    for (uint32_t r : rootsToKill) {
        kill(r);
        first = std::min(first, r);
    }
    for (uint32_t i = first + 1; i < count(); ++i)
        if (!(flags[i] & kFlagDead) && parent[i] != kNone && (flags[parent[i]] & kFlagDead)) kill(i);
}

void Index::appendPath(uint32_t id, std::string& out) const {
    // Any depth: a fixed-size chain cut deep paths off at the top.
    thread_local std::vector<uint32_t> chain;
    chain.clear();
    for (uint32_t c = id; c != kNone; c = parent[c]) chain.push_back(c);
    int n = int(chain.size());
    for (int i = n - 1; i >= 0; --i) {
        std::string_view nm = name(chain[i]);
        if (i != n - 1 && (out.empty() || out.back() != '/')) out.push_back('/');
        out.append(nm.data(), nm.size());
    }
}

std::string Index::path(uint32_t id) const {
    std::string s;
    appendPath(id, s);
    return s;
}

int Index::depth(uint32_t id) const {
    int d = 0;
    for (uint32_t c = parent[id]; c != kNone; c = parent[c]) ++d;
    return d;
}

bool Index::isUnder(uint32_t id, uint32_t anc) const {
    for (uint32_t c = id; c != kNone; c = parent[c])
        if (c == anc) return true;
    return false;
}

std::vector<uint32_t> Index::roots() const {
    std::vector<uint32_t> r;
    for (uint32_t i = 0; i < count(); ++i)
        if ((flags[i] & kFlagRoot) && !(flags[i] & kFlagDead)) r.push_back(i);
    return r;
}

uint32_t Index::childDir(uint32_t par, std::string_view n) const {
    auto it = dirMap.find(dirKey(par, n));
    if (it != dirMap.end() && parent[it->second] == par && name(it->second) == n && !isDead(it->second))
        return it->second;
    return kNone;
}

uint32_t Index::lookupDir(std::string_view p) const {
    // Longest root that prefixes the path, then walk the components.
    uint32_t best = kNone;
    size_t bestLen = 0;
    for (uint32_t r : roots()) {
        std::string_view rn = name(r);
        bool prefix = p.size() >= rn.size() && p.compare(0, rn.size(), rn) == 0 &&
                      (p.size() == rn.size() || p[rn.size()] == '/' || rn == "/");
        if (prefix && rn.size() >= bestLen) {
            best = r;
            bestLen = rn.size();
        }
    }
    if (best == kNone) return kNone;
    uint32_t cur = best;
    size_t pos = bestLen;
    while (pos < p.size()) {
        while (pos < p.size() && p[pos] == '/') ++pos;
        if (pos >= p.size()) break;
        size_t end = p.find('/', pos);
        if (end == std::string_view::npos) end = p.size();
        cur = childDir(cur, p.substr(pos, end - pos));
        if (cur == kNone) return kNone;
        pos = end;
    }
    return cur;
}

void Index::rebuildDirMap() {
    dirMap.clear();
    dirMap.reserve(count() / 8);
    for (uint32_t i = 0; i < count(); ++i)
        if ((flags[i] & kFlagDir) && !(flags[i] & kFlagDead)) dirMap[dirKey(parent[i], name(i))] = i;
}

std::vector<uint32_t> Index::children(uint32_t par) const {
    std::vector<uint32_t> out;
    for (uint32_t i = par + 1; i < count(); ++i)
        if (parent[i] == par && !(flags[i] & kFlagDead)) out.push_back(i);
    return out;
}

size_t Index::compact() {
    if (dead == 0) return 0;
    std::vector<uint32_t> remap(count(), kNone);
    Index out;
    out.names.reserve(names.size());
    out.nameOff.reserve(liveCount());
    out.parent.reserve(liveCount());
    out.size.reserve(liveCount());
    out.mtime.reserve(liveCount());
    out.flags.reserve(liveCount());
    for (uint32_t i = 0; i < count(); ++i) {
        if (flags[i] & kFlagDead) continue;
        uint32_t p = parent[i] == kNone ? kNone : remap[parent[i]];
        if (parent[i] != kNone && p == kNone) continue;  // orphan of a dead folder
        remap[i] = out.add(name(i), p, sizeOf(i), mtime[i], flags[i]);
    }
    size_t removed = count() - out.count();
    *this = std::move(out);
    shrink();
    return removed;
}

void Index::shrink() {
    names.shrink_to_fit();
    nameOff.shrink_to_fit();
    parent.shrink_to_fit();
    size.shrink_to_fit();
    mtime.shrink_to_fit();
    flags.shrink_to_fit();
}

size_t Index::memoryBytes() const {
    return names.capacity() + nameOff.capacity() * 4 + parent.capacity() * 4 + size.capacity() * 8 +
           mtime.capacity() * 4 + flags.capacity() + dirMap.size() * 32 + dirMap.bucket_count() * 8 +
           bigSize.size() * 32;
}

void Index::clear() { *this = Index(); }

namespace {
constexpr char kMagic[8] = {'B', 'R', 'W', 'I', 'D', 'X', '0', '2'};

template <class T>
bool writeVec(FILE* f, const std::vector<T>& v) {
    uint64_t n = v.size();
    return fwrite(&n, 8, 1, f) == 1 && (n == 0 || fwrite(v.data(), sizeof(T), n, f) == n);
}
template <class T>
bool readVec(FILE* f, std::vector<T>& v) {
    uint64_t n = 0;
    if (fread(&n, 8, 1, f) != 1 || n > (1ull << 34)) return false;
    v.resize(n);
    return n == 0 || fread(v.data(), sizeof(T), n, f) == n;
}
}  // namespace

bool Index::save(const std::string& file, std::string& err) const {
    std::string tmp = file + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) {
        err = "cannot write " + tmp;
        return false;
    }
    uint64_t deadCount = dead;
    bool ok = fwrite(kMagic, 8, 1, f) == 1 && fwrite(&deadCount, 8, 1, f) == 1 && writeVec(f, names) &&
              writeVec(f, nameOff) && writeVec(f, parent) && writeVec(f, size) && writeVec(f, mtime) &&
              writeVec(f, flags);
    std::vector<uint64_t> big;
    for (auto& [id, v] : bigSize) {
        big.push_back(id);
        big.push_back(v);
    }
    ok = ok && writeVec(f, big);
    ok = (std::fclose(f) == 0) && ok;
    if (!ok || std::rename(tmp.c_str(), file.c_str()) != 0) {
        std::remove(tmp.c_str());
        err = "write failed: " + file;
        return false;
    }
    return true;
}

bool Index::load(const std::string& file, std::string& err) {
    FILE* f = std::fopen(file.c_str(), "rb");
    if (!f) {
        err = "no snapshot";
        return false;
    }
    char magic[8];
    uint64_t deadCount = 0;
    Index in;
    bool ok = fread(magic, 8, 1, f) == 1 && std::memcmp(magic, kMagic, 8) == 0 && fread(&deadCount, 8, 1, f) == 1 &&
              readVec(f, in.names) && readVec(f, in.nameOff) && readVec(f, in.parent) && readVec(f, in.size) &&
              readVec(f, in.mtime) && readVec(f, in.flags);
    std::vector<uint64_t> big;
    ok = ok && readVec(f, big) && big.size() % 2 == 0;
    std::fclose(f);
    for (size_t i = 0; ok && i + 1 < big.size(); i += 2) in.bigSize[uint32_t(big[i])] = big[i + 1];
    size_t n = in.nameOff.size();
    ok = ok && in.parent.size() == n && in.size.size() == n && in.mtime.size() == n && in.flags.size() == n &&
         (n == 0 || (!in.names.empty() && in.names.back() == '\0'));
    // Every name must start after the previous one's NUL, or name() would compute a negative length.
    ok = ok && (n == 0 || in.nameOff[0] == 0);
    for (size_t i = 0; ok && i < n; ++i)
        ok = in.nameOff[i] < in.names.size() &&
             (i == 0 || (in.nameOff[i] > in.nameOff[i - 1] && in.names[in.nameOff[i] - 1] == '\0')) &&
             (in.parent[i] == kNone || in.parent[i] < i);
    if (!ok) {
        err = "snapshot is damaged or from another version";
        return false;
    }
    in.dead = deadCount;
    *this = std::move(in);
    rebuildDirMap();
    return true;
}

}  // namespace burrow
