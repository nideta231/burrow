#include "index/search.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>

namespace burrow {

namespace {

int threadCount(int requested) {
    if (requested > 0) return requested;
    return int(std::min(8u, std::max(1u, std::thread::hardware_concurrency())));
}

bool isAlnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (unsigned char)c >= 0x80;
}

bool systemTop(std::string_view n) {
    static const char* sys[] = {"usr", "var", "opt", "etc", "lib", "lib64", "lib32", "bin", "sbin", "srv", "boot", "snap"};
    for (const char* s : sys)
        if (n == s) return true;
    return false;
}

bool noisyDir(std::string_view n) {
    static const char* noisy[] = {"node_modules", ".git", ".cache", "__pycache__", "target", "build", ".gradle",
                                  ".npm", ".cargo", ".rustup", "site-packages", "dist", ".venv", "venv", ".local"};
    for (const char* s : noisy)
        if (n == s) return true;
    return false;
}

template <class Fn>
void parallelFor(size_t n, int threads, Fn fn) {
    threads = threadCount(threads);
    if (n < 20000) threads = 1;
    std::vector<std::thread> pool;
    size_t chunk = (n + threads - 1) / threads;
    for (int t = 0; t < threads; ++t) {
        size_t a = t * chunk, b = std::min(n, a + chunk);
        if (a >= b) break;
        if (threads == 1) {
            fn(t, a, b);
            break;
        }
        pool.emplace_back([=, &fn] { fn(t, a, b); });
    }
    for (auto& th : pool) th.join();
}

}  // namespace

int32_t scoreEntry(const Index& ix, uint32_t id, const std::vector<std::string>& words, uint32_t now) {
    std::string_view nm = ix.name(id);
    thread_local std::string folded;
    for (const std::string& w : words)
        if (hasNonAscii(w)) {  // "ärger" must score against "Ärger.txt" too
            foldInto(nm, folded);
            nm = folded;
            break;
        }
    int32_t s = 0;
    for (const std::string& w : words) {
        if (w.empty()) continue;
        // Find the best position of the word in the name.
        size_t best = 0;
        for (size_t i = 0; i + w.size() <= nm.size(); ++i) {
            size_t k = 0;
            while (k < w.size() && foldc(nm[i + k]) == w[k]) ++k;
            if (k != w.size()) continue;
            size_t v = 100;
            if (i == 0) v = (w.size() == nm.size()) ? 1000 : 520;
            else if (!isAlnum(nm[i - 1])) v = 320;
            // Exact name except the extension ("report" vs "report.pdf").
            if (i == 0 && i + w.size() < nm.size() && nm[i + w.size()] == '.' &&
                nm.find('.', i + w.size() + 1) == std::string_view::npos)
                v = 800;
            best = std::max(best, v);
            if (best >= 1000) break;
        }
        s += int32_t(best);
    }
    uint8_t fl = ix.flags[id];
    if (fl & kFlagDir) s += 40;
    if (fl & kFlagHidden) s -= 220;
    int depth = 0;
    uint32_t top = id, c = id;
    for (; ix.parent[c] != kNone; c = ix.parent[c]) {
        ++depth;
        top = c;
        if (c != id && noisyDir(ix.name(c))) s -= 160;
    }
    if (ix.name(c) == "/" && top != c && systemTop(ix.name(top))) s -= 320;
    s -= depth * 3;
    s -= int32_t(nm.size() / 6);
    uint32_t age = now > ix.mtime[id] ? now - ix.mtime[id] : 0;
    if (age < 7 * 86400) s += 80;
    else if (age < 30 * 86400) s += 40;
    return s;
}

int32_t fuzzyScore(std::string_view name, const std::string& w) {
    if (w.size() < 3) return 0;
    auto subseq = [&](const std::string& word, int skip) -> int32_t {
        size_t pos = 0, first = std::string::npos, last = 0;
        for (size_t k = 0; k < word.size(); ++k) {
            if (int(k) == skip) continue;
            char c = word[k];
            while (pos < name.size() && foldc(name[pos]) != c) ++pos;
            if (pos >= name.size()) return 0;
            if (first == std::string::npos) first = pos;
            last = pos++;
        }
        size_t span = last - first + 1;
        size_t used = word.size() - (skip >= 0 ? 1 : 0);
        if (span > used * 2 + 2) return 0;  // letters scattered over the name: not a typo
        return int32_t(600 - (span - used) * 40 - (skip >= 0 ? 120 : 0) - int32_t(first) * 4);
    };
    int32_t best = subseq(w, -1);
    if (best <= 0 && w.size() >= 4)
        for (size_t k = 0; k < w.size(); ++k) best = std::max(best, subseq(w, int(k)));
    return best;
}

SearchResult runSearch(const Index& ix, const Query& q, SortKey sort, bool desc, size_t offset, size_t limit,
                       int threads) {
    auto t0 = std::chrono::steady_clock::now();
    SearchResult r;
    std::vector<std::string> words = q.plainWords();
    uint32_t now = uint32_t(std::time(nullptr));
    int T = threadCount(threads);
    std::vector<std::vector<Hit>> parts(T);
    size_t n = ix.count();
    parallelFor(n, T, [&](int t, size_t a, size_t b) {
        MatchContext ctx;
        auto& out = parts[t];
        for (size_t i = a; i < b; ++i) {
            uint8_t fl = ix.flags[i];
            if (fl & kFlagDead) continue;
            if (!matchEntry(ix, uint32_t(i), q, ctx)) continue;
            out.push_back({uint32_t(i), sort == SortKey::Relevance ? scoreEntry(ix, uint32_t(i), words, now) : 0});
        }
    });
    std::vector<Hit> hits;
    size_t total = 0;
    for (auto& p : parts) total += p.size();
    hits.reserve(total);
    for (auto& p : parts) hits.insert(hits.end(), p.begin(), p.end());

    if (hits.empty() && !words.empty()) {
        // Typo-tolerant second pass: keep the non-word filters, relax the words.
        Query relaxed = q;
        for (auto& g : relaxed.all)
            g.erase(std::remove_if(g.begin(), g.end(), [](const Term& t) { return t.kind == TermKind::Text && !t.negate; }),
                    g.end());
        relaxed.all.erase(std::remove_if(relaxed.all.begin(), relaxed.all.end(), [](auto& g) { return g.empty(); }),
                          relaxed.all.end());
        parallelFor(n, T, [&](int t, size_t a, size_t b) {
            MatchContext ctx;
            auto& out = parts[t];
            out.clear();
            for (size_t i = a; i < b; ++i) {
                if (ix.flags[i] & kFlagDead) continue;
                std::string_view nm = ix.name(uint32_t(i));
                int32_t s = 0;
                bool ok = true;
                for (const std::string& w : words) {
                    int32_t f = fuzzyScore(nm, w);
                    if (f <= 0) {
                        ok = false;
                        break;
                    }
                    s += f;
                }
                if (!ok || !matchEntry(ix, uint32_t(i), relaxed, ctx)) continue;
                out.push_back({uint32_t(i), s + scoreEntry(ix, uint32_t(i), {}, now)});
            }
        });
        for (auto& p : parts) hits.insert(hits.end(), p.begin(), p.end());
        r.fuzzy = !hits.empty();
        if (sort == SortKey::Relevance || r.fuzzy) sort = SortKey::Relevance;
    }
    r.total = hits.size();

    auto nameLess = [&](uint32_t a, uint32_t b) {
        std::string_view x = ix.name(a), y = ix.name(b);
        size_t m = std::min(x.size(), y.size());
        for (size_t i = 0; i < m; ++i) {
            char cx = foldc(x[i]), cy = foldc(y[i]);
            if (cx != cy) return cx < cy;
        }
        return x.size() < y.size();
    };
    auto extOf = [&](uint32_t a) {
        std::string_view nm = ix.name(a);
        size_t d = nm.rfind('.');
        return (ix.flags[a] & kFlagDir) ? std::string_view() : d == std::string_view::npos ? std::string_view("~") : nm.substr(d + 1);
    };
    std::function<bool(const Hit&, const Hit&)> less;
    switch (sort) {
        case SortKey::Relevance:
            less = [&](const Hit& a, const Hit& b) { return a.score != b.score ? a.score > b.score : nameLess(a.id, b.id); };
            break;
        case SortKey::Name:
            less = [&](const Hit& a, const Hit& b) { return desc ? nameLess(b.id, a.id) : nameLess(a.id, b.id); };
            break;
        case SortKey::Size:
            less = [&](const Hit& a, const Hit& b) {
                uint64_t sa = ix.sizeOf(a.id), sb = ix.sizeOf(b.id);
                return sa != sb ? (desc ? sa > sb : sa < sb) : nameLess(a.id, b.id);
            };
            break;
        case SortKey::Modified:
            less = [&](const Hit& a, const Hit& b) {
                return ix.mtime[a.id] != ix.mtime[b.id]
                           ? (desc ? ix.mtime[a.id] > ix.mtime[b.id] : ix.mtime[a.id] < ix.mtime[b.id])
                           : nameLess(a.id, b.id);
            };
            break;
        case SortKey::Kind:
            less = [&](const Hit& a, const Hit& b) {
                auto ea = extOf(a.id), eb = extOf(b.id);
                if (ea != eb) return desc ? ea > eb : ea < eb;
                return nameLess(a.id, b.id);
            };
            break;
        case SortKey::Path: {
            // Full paths are built only for the sort; fine for the sizes a path sort is used on.
            std::vector<std::pair<std::string, Hit>> keyed;
            keyed.reserve(hits.size());
            for (const Hit& h : hits) keyed.emplace_back(fold(ix.path(h.id)), h);
            std::sort(keyed.begin(), keyed.end(), [&](auto& a, auto& b) { return desc ? a.first > b.first : a.first < b.first; });
            for (size_t i = 0; i < hits.size(); ++i) hits[i] = keyed[i].second;
            break;
        }
    }
    size_t want = std::min(hits.size(), offset + limit);
    if (less) std::partial_sort(hits.begin(), hits.begin() + want, hits.end(), less);
    if (offset < want) r.hits.assign(hits.begin() + offset, hits.begin() + want);
    r.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return r;
}

std::vector<uint32_t> allMatches(const Index& ix, const Query& q, size_t cap, int threads) {
    int T = threadCount(threads);
    std::vector<std::vector<uint32_t>> parts(T);
    parallelFor(ix.count(), T, [&](int t, size_t a, size_t b) {
        MatchContext ctx;
        for (size_t i = a; i < b && parts[t].size() < cap; ++i) {
            if (ix.flags[i] & (kFlagDead | kFlagDir | kFlagLink)) continue;
            if (matchEntry(ix, uint32_t(i), q, ctx)) parts[t].push_back(uint32_t(i));
        }
    });
    std::vector<uint32_t> out;
    for (auto& p : parts) out.insert(out.end(), p.begin(), p.end());
    if (out.size() > cap) out.resize(cap);
    return out;
}

namespace {

bool skipByExtension(const std::string& path) {
    size_t slash = path.rfind('/');
    size_t dot = path.rfind('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return false;
    std::string e = fold(path.substr(dot + 1));
    const char* k = kindOfExtension(e);
    if (k && (!std::strcmp(k, "pic") || !std::strcmp(k, "video") || !std::strcmp(k, "audio") || !std::strcmp(k, "zip")))
        return e != "svg";
    static const char* bin[] = {"so", "o", "a", "exe", "dll", "bin", "class", "pyc", "db", "sqlite", "woff", "woff2",
                                "ttf", "otf", "pack", "idx", "img", "qcow2", "vdi", "pdf"};
    for (const char* b : bin)
        if (e == b) return true;
    return false;
}

}  // namespace

void contentSearch(const std::vector<std::string>& paths, const std::string& needle, bool cs,
                   const std::atomic<bool>& cancel, const std::function<void(ContentHit&&)>& onHit,
                   std::atomic<uint64_t>* scanned, int threads) {
    if (needle.empty()) return;
    std::string n = cs ? needle : fold(needle);
    std::atomic<size_t> next{0};
    std::mutex outMu;
    int T = threadCount(threads);
    auto worker = [&] {
        for (;;) {
            if (cancel) return;
            size_t i = next++;
            if (i >= paths.size()) return;
            const std::string& p = paths[i];
            if (scanned) ++*scanned;
            if (skipByExtension(p)) continue;
            int fd = open(p.c_str(), O_RDONLY | O_CLOEXEC | O_NOATIME);
            if (fd < 0) fd = open(p.c_str(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) continue;
            struct stat st;
            if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size == 0 || st.st_size > (64 << 20)) {
                close(fd);
                continue;
            }
            size_t len = size_t(st.st_size);
            void* m = mmap(nullptr, len, PROT_READ, MAP_PRIVATE, fd, 0);
            close(fd);
            if (m == MAP_FAILED) continue;
            const char* data = static_cast<const char*>(m);
            if (std::memchr(data, 0, std::min<size_t>(len, 4096))) {
                munmap(m, len);
                continue;
            }
            std::string_view hay(data, len);
            size_t at = std::string::npos;
            if (cs) {
                at = hay.find(n);
            } else {
                const char f = n[0], fu = (f >= 'a' && f <= 'z') ? char(f - 32) : f;
                for (size_t k = 0; k + n.size() <= len; ++k) {
                    if (data[k] != f && data[k] != fu) continue;
                    size_t j = 1;
                    while (j < n.size() && foldc(data[k + j]) == n[j]) ++j;
                    if (j == n.size()) {
                        at = k;
                        break;
                    }
                }
            }
            if (at != std::string::npos) {
                ContentHit h;
                h.path = p;
                h.line = 1 + int(std::count(data, data + at, '\n'));
                size_t ls = hay.rfind('\n', at);
                ls = ls == std::string::npos ? 0 : ls + 1;
                size_t le = hay.find('\n', at);
                if (le == std::string::npos) le = len;
                if (at - ls > 60) ls = at - 60;
                if (le - ls > 160) le = ls + 160;
                h.snippet.assign(data + ls, le - ls);
                for (char& c : h.snippet)
                    if (c == '\t' || c == '\r') c = ' ';
                std::lock_guard<std::mutex> lk(outMu);
                onHit(std::move(h));
            }
            munmap(m, len);
        }
    };
    std::vector<std::thread> pool;
    for (int t = 0; t < T; ++t) pool.emplace_back(worker);
    for (auto& th : pool) th.join();
}

}  // namespace burrow
