// Command-line front end: `burrow search`, `burrow status`, `burrow daemon`, `burrow bench`.
#include "cli.h"

#include <malloc.h>
#include <sys/resource.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>
#include <algorithm>
#include <cstdlib>
#include <unordered_map>

#include "fs/du.h"
#include "index/engine.h"
#include "index/scanner.h"
#include "index/search.h"
#include "index/service.h"

namespace burrow {

namespace {

std::string humanBytes(uint64_t b) {
    const char* u[] = {"B", "KB", "MB", "GB", "TB"};
    double v = double(b);
    int i = 0;
    while (v >= 1024 && i < 4) {
        v /= 1024;
        ++i;
    }
    char s[32];
    std::snprintf(s, sizeof s, i == 0 ? "%.0f %s" : "%.1f %s", v, u[i]);
    return s;
}

long rssKb() {
    FILE* f = std::fopen("/proc/self/status", "r");
    if (!f) return 0;
    char line[256];
    long kb = 0;
    while (std::fgets(line, sizeof line, f))
        if (!std::strncmp(line, "VmRSS:", 6)) kb = std::atol(line + 6);
    std::fclose(f);
    return kb;
}

int usage() {
    std::puts(
        "Burrow - a fast, light file manager with instant search\n\n"
        "  burrow [folder]                 open the file manager\n"
        "  burrow search <query...>        search the index (see `burrow help search`)\n"
        "      --limit N  --sort relevance|name|path|size|modified|kind  --desc  --in <folder>  --long\n"
        "  burrow grep <text> [--in <folder>] [query...]   files whose content contains <text>\n"
        "  burrow status                   index service status\n"
        "  burrow daemon [--foreground]    run the index service (normally started on demand)\n"
        "  burrow rebuild                  re-scan every drive\n"
        "  burrow stop                     stop the index service\n"
        "  burrow du [folder] [--top N] [--all-drives]   what takes the space: biggest folders, files and types\n"
        "  burrow bench [--system] [--everything] [roots...]   scan + search benchmark\n"
        "  burrow version");
    return 0;
}

int searchHelp() {
    std::puts(
        "Search syntax\n"
        "  report pdf          both words in the name           report | invoice   either word\n"
        "  !draft              exclude                           \"annual report\"    exact phrase\n"
        "  *.rs  rep?rt        wildcards (whole name)            src/ui             match the full path\n"
        "  ext:pdf;docx        extensions                        type:file|folder\n"
        "  size:>10mb  size:1mb..50mb  size:large               dm:today|week|month|>2026-01-01\n"
        "  pic: video: audio: doc: zip: code:                    in:~/Workspace  parent:~/Downloads\n"
        "  path:invoices       regex:^IMG_\\d+\\.jpg$             case:   hidden:no\n"
        "  content:\"some text\" files whose content has the text");
    return 0;
}

}  // namespace

// `burrow du`: the disk usage view as text (same scanner as the window's Disk usage).
int duCommand(int argc, char** argv) {
    std::string root;
    size_t top = 15;
    fs::DuOptions o;
    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--top" && i + 1 < argc) top = size_t(std::max(1, std::atoi(argv[++i])));
        else if (a == "--all-drives") o.oneFileSystem = false;
        else if (a == "-h" || a == "--help") return usage();
        else root = a;
    }
    if (root.empty()) {
        char buf[4096];
        root = getcwd(buf, sizeof buf) ? buf : ".";
    } else if (root[0] != '/') {
        char buf[4096];
        if (char* r = realpath(root.c_str(), buf)) root = r;
    }
    auto s = fs::DuScan::start(root, o);
    s->wait();
    if (!s->error.empty()) {
        std::fprintf(stderr, "%s\n", s->error.c_str());
        return 1;
    }
    const fs::DuTree& t = s->tree;
    const fs::DuNode& r = t.nodes[0];
    std::printf("%s  %s in %u files, %u folders (%.2f s)\n", t.rootPath.c_str(), humanBytes(r.size).c_str(), r.files, r.folders,
                s->seconds);
    if (t.errors) std::printf("  %u folders could not be read\n", t.errors);
    auto bar = [](double f) {
        std::string b;
        int n = int(f * 20 + 0.5);
        for (int i = 0; i < 20; ++i) b += i < n ? "\u2588" : "\u00b7";
        return b;
    };
    std::puts("\nBiggest in this folder");
    for (uint32_t k = 0; k < r.childCount && k < top; ++k) {
        uint32_t c = t.child(0, k);
        double f = r.size ? double(t.nodes[c].size) / double(r.size) : 0;
        std::printf("  %10s  %s %5.1f%%  %s%s\n", humanBytes(t.nodes[c].size).c_str(), bar(f).c_str(), f * 100, t.name(c),
                    t.nodes[c].dir ? "/" : "");
    }
    // Biggest single files anywhere below.
    std::vector<uint32_t> files;
    for (uint32_t i = 1; i < t.nodes.size(); ++i)
        if (!t.nodes[i].dir) files.push_back(i);
    size_t nf = std::min(top, files.size());
    std::partial_sort(files.begin(), files.begin() + long(nf), files.end(),
                      [&](uint32_t x, uint32_t y) { return t.nodes[x].size > t.nodes[y].size; });
    std::puts("\nBiggest files");
    for (size_t k = 0; k < nf; ++k) std::printf("  %10s  %s\n", humanBytes(t.nodes[files[k]].size).c_str(), t.path(files[k]).c_str());
    std::puts("\nBy type");
    for (size_t k = 0; k < t.exts.size() && k < top; ++k) {
        const fs::DuExt& e = t.exts[k];
        double f = r.size ? double(e.bytes) / double(r.size) : 0;
        std::printf("  %10s  %5.1f%%  %-14s %u files\n", humanBytes(e.bytes).c_str(), f * 100,
                    e.ext.empty() ? "(no extension)" : ("." + e.ext).c_str(), e.files);
    }
    return 0;
}

int runCli(int argc, char** argv) {
    std::string cmd = argc > 1 ? argv[1] : "";
    if (cmd == "du") return duCommand(argc, argv);
    if (cmd == "help" || cmd == "--help" || cmd == "-h") {
        if (argc > 2 && std::string(argv[2]) == "search") return searchHelp();
        return usage();
    }
    if (cmd == "version" || cmd == "--version") {
        std::printf("burrow %s\n", BURROW_VERSION);
        return 0;
    }
    if (cmd == "daemon") {
        bool fg = argc > 2 && std::string(argv[2]) == "--foreground";
        return runDaemon(fg);
    }
    if (cmd == "search" || cmd == "grep") {
        std::string query, scope;
        size_t limit = 50;
        bool desc = false, longFmt = false;
        SortKey sort = SortKey::Relevance;
        std::string grepText;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--limit" && i + 1 < argc) limit = std::strtoul(argv[++i], nullptr, 10);
            else if (a == "--sort" && i + 1 < argc) sort = sortFromName(argv[++i]);
            else if (a == "--desc") desc = true;
            else if (a == "--long" || a == "-l") longFmt = true;
            else if (a == "--in" && i + 1 < argc) scope = argv[++i];
            else if (cmd == "grep" && grepText.empty()) grepText = a;
            else query += (query.empty() ? "" : " ") + a;
        }
        if (!scope.empty() && scope[0] != '/') {
            char cwd[4096];
            if (getcwd(cwd, sizeof cwd)) scope = std::string(cwd) + "/" + scope;
        }
        IndexClient c;
        std::string err;
        if (!c.connect(true, err)) {
            std::fprintf(stderr, "burrow: %s\n", err.c_str());
            return 1;
        }
        if (cmd == "grep") {
            if (grepText.empty()) return usage();
            std::string q = query + " content:\"" + grepText + "\"";
            std::atomic<bool> cancel{false};
            uint64_t scanned = 0, hits = 0;
            c.content(q, scope, cancel,
                      [&](ContentHit&& h) {
                          ++hits;
                          std::printf("%s:%d: %s\n", h.path.c_str(), h.line, h.snippet.c_str());
                      },
                      scanned, err);
            std::fprintf(stderr, "%llu files with a match, %llu files read\n", (unsigned long long)hits,
                         (unsigned long long)scanned);
            return 0;
        }
        Page p;
        if (!c.search(query, sort, desc, 0, limit, scope, p, err)) {
            std::fprintf(stderr, "burrow: %s\n", err.c_str());
            return 1;
        }
        for (const Row& r : p.rows) {
            if (longFmt) {
                char when[32];
                time_t t = r.mtime;
                std::strftime(when, sizeof when, "%Y-%m-%d %H:%M", localtime(&t));
                std::printf("%10s  %s  %s%s\n", (r.flags & kFlagDir) ? "folder" : humanBytes(r.size).c_str(), when,
                            r.path.c_str(), (r.flags & kFlagDir) ? "/" : "");
            } else {
                std::puts(r.path.c_str());
            }
        }
        if (!p.error.empty()) std::fprintf(stderr, "note: %s\n", p.error.c_str());
        std::fprintf(stderr, "%llu matches%s in %.2f ms\n", (unsigned long long)p.total,
                     p.fuzzy ? " (typo-tolerant)" : "", p.ms);
        return 0;
    }
    if (cmd == "status" || cmd == "rebuild" || cmd == "stop") {
        IndexClient c;
        std::string err;
        if (!c.connect(cmd != "stop", err)) {
            std::fprintf(stderr, "burrow: %s\n", err.c_str());
            return cmd == "stop" ? 0 : 1;
        }
        if (cmd == "rebuild") return c.rebuild() ? 0 : 1;
        if (cmd == "stop") return c.quit() ? 0 : 1;
        EngineStatus s;
        if (!c.status(s, err)) return 1;
        std::printf("entries   %llu (%llu files, %llu folders)\n", (unsigned long long)s.entries,
                    (unsigned long long)s.files, (unsigned long long)s.folders);
        std::printf("memory    %s (index arrays)\n", humanBytes(s.memoryBytes).c_str());
        std::printf("state     %s\n", s.scanning ? "scanning" : "ready");
        std::printf("watching  %d folders live, the rest checked every minute\n", s.watches);
        for (auto& r : s.roots) std::printf("root      %s\n", r.c_str());
        return 0;
    }
    if (cmd == "bench") {
        EngineConfig cfg = loadEngineConfig();
        bool everything = false;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--everything") everything = true;
            else if (a == "--system") cfg.includeSystem = true;
            else cfg.roots.push_back(a);
        }
        if (everything) {
            cfg.includeSystem = true;
            cfg.smartExcludes = false;
        }
        ScanOptions opt = scanOptionsFor(cfg);
        for (auto& r : opt.roots) std::printf("root      %s\n", r.c_str());
        Index ix;
        std::shared_mutex mu;
        ScanProgress prog;
        long rss0 = rssKb();
        auto t0 = std::chrono::steady_clock::now();
        scanAll(ix, mu, opt, prog);
        double scanS = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        long peak = rssKb();
        malloc_trim(0);  // the service does the same after a scan
        long rss1 = rssKb();
        std::printf("peak      %.1f MB RSS while scanning\n", peak / 1024.0);
        std::printf("scan      %zu entries in %.2f s (%.0f entries/s)\n", ix.count(), scanS, ix.count() / scanS);
        std::printf("memory    index arrays %s, process grew by %.1f MB (RSS now %.1f MB)\n",
                    humanBytes(ix.memoryBytes()).c_str(), (rss1 - rss0) / 1024.0, rss1 / 1024.0);
        if (std::getenv("BURROW_BENCH_DETAIL")) {
            // Where the entries are (subtree sizes 3 levels below each root) and how often names repeat.
            std::vector<uint64_t> sub(ix.count(), 0);
            for (size_t i = ix.count(); i-- > 0;) {
                sub[i] += 1;
                if (ix.parent[i] != kNone) sub[ix.parent[i]] += sub[i];
            }
            std::vector<std::pair<uint64_t, uint32_t>> big;
            for (uint32_t i = 0; i < ix.count(); ++i)
                if ((ix.flags[i] & kFlagDir) && ix.depth(i) >= 1 && ix.depth(i) <= 3) big.emplace_back(sub[i], i);
            std::sort(big.rbegin(), big.rend());
            for (size_t k = 0; k < big.size() && k < 30; ++k)
                std::printf("  %8llu  %s\n", (unsigned long long)big[k].first, ix.path(big[k].second).c_str());
            std::unordered_map<std::string_view, uint32_t> uniq;
            size_t uniqBytes = 0;
            for (uint32_t i = 0; i < ix.count(); ++i)
                if (uniq.emplace(ix.name(i), 1).second) uniqBytes += ix.name(i).size() + 1;
            std::printf("names     %zu unique of %zu (%.1f MB unique vs %.1f MB stored)\n", uniq.size(), ix.count(),
                        uniqBytes / 1048576.0, ix.names.size() / 1048576.0);
        }
        const char* queries[] = {"invoice", "main.rs", "ext:pdf", "*.png", "zzqqxx", "report pdf",
                                 "size:>100mb", "dm:week", "invoce", "pic: dm:year"};
        for (const char* qs : queries) {
            Query q = parseQuery(qs, homeDir(), std::time(nullptr));
            bindQuery(q, ix);
            double best = 1e9;
            SearchResult r;
            for (int k = 0; k < 5; ++k) {
                r = runSearch(ix, q, SortKey::Relevance, false, 0, 100);
                best = std::min(best, r.ms);
            }
            std::printf("search    %-14s %8llu matches  %7.2f ms%s\n", qs, (unsigned long long)r.total, best,
                        r.fuzzy ? "  (typo-tolerant)" : "");
        }
        std::string err;
        std::string snap = cacheDir() + "/bench-index.bin";
        auto t1 = std::chrono::steady_clock::now();
        ix.save(snap, err);
        double saveMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
        Index again;
        auto t2 = std::chrono::steady_clock::now();
        again.load(snap, err);
        double loadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t2).count();
        std::printf("snapshot  save %.0f ms, load %.0f ms\n", saveMs, loadMs);
        unlink(snap.c_str());
        return 0;
    }
    return -1;  // not a CLI command: open the window
}

}  // namespace burrow
