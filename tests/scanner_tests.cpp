#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cstdlib>
#include <mutex>
#include <shared_mutex>
#include <thread>

#include "index/engine.h"
#include "index/scanner.h"
#include "index/search.h"
#include "test.h"

using namespace burrow;

namespace {
void rmrf(const std::string& p) { std::system(("rm -rf '" + p + "'").c_str()); }

uint32_t find(const Index& ix, const std::string& path) {
    for (uint32_t i = 0; i < ix.count(); ++i)
        if (!ix.isDead(i) && ix.path(i) == path) return i;
    return kNone;
}
}  // namespace

TEST(scanner_full_scan) {
    std::string d = t::tempDir("scan");
    t::writeFile(d + "/a/one.txt", "1");
    t::writeFile(d + "/a/b/two.md", "22");
    t::writeFile(d + "/.hidden/three", "333");
    for (int i = 0; i < 300; ++i) t::writeFile(d + "/many/f" + std::to_string(i), "x");
    Index ix;
    std::shared_mutex mu;
    ScanOptions opt;
    opt.roots = {d};
    opt.threads = 4;
    ScanProgress prog;
    scanAll(ix, mu, opt, prog);
    CHECK_EQ(ix.liveCount(), size_t(1 + 4 + 3 + 300));  // root, 4 folders (a, a/b, .hidden, many), 3 files, 300 files
    uint32_t two = find(ix, d + "/a/b/two.md");
    CHECK(two != kNone);
    CHECK_EQ(ix.sizeOf(two), uint64_t(2));
    CHECK(ix.flags[find(ix, d + "/.hidden/three")] & kFlagHidden);
    CHECK(!(ix.flags[two] & kFlagHidden));
    CHECK(ix.lookupDir(d + "/a/b") != kNone);
    for (uint32_t i = 0; i < ix.count(); ++i) CHECK(ix.parent[i] == kNone || ix.parent[i] < i);
    rmrf(d);
}

TEST(scanner_excludes) {
    std::string d = t::tempDir("excl");
    t::writeFile(d + "/keep/x", "1");
    t::writeFile(d + "/skip/y", "1");
    Index ix;
    std::shared_mutex mu;
    ScanOptions opt;
    opt.roots = {d};
    opt.excludes = {d + "/skip"};
    ScanProgress prog;
    scanAll(ix, mu, opt, prog);
    CHECK(find(ix, d + "/keep/x") != kNone);
    CHECK(find(ix, d + "/skip/y") == kNone);
    CHECK(isExcluded(d + "/skip/deeper", opt.excludes));
    CHECK(!isExcluded(d + "/skipper", opt.excludes));
    rmrf(d);
}

TEST(scanner_rescan_and_sweep_follow_changes) {
    std::string d = t::tempDir("sweep");
    t::writeFile(d + "/docs/old.txt", "1");
    t::writeFile(d + "/docs/keep.txt", "1");
    Index ix;
    std::shared_mutex mu;
    ScanOptions opt;
    opt.roots = {d};
    ScanProgress prog;
    scanAll(ix, mu, opt, prog);
    // Change the disk: delete, add a file, add a folder with content, rename.
    unlink((d + "/docs/old.txt").c_str());
    t::writeFile(d + "/docs/new.txt", "new");
    t::writeFile(d + "/docs/sub/deep/file.bin", "abc");
    rename((d + "/docs/keep.txt").c_str(), (d + "/docs/kept.txt").c_str());
    // Folder mtimes have 1 s resolution in the index: force them to differ.
    struct timespec ts[2] = {{0, UTIME_OMIT}, {1, 0}};
    utimensat(AT_FDCWD, (d + "/docs").c_str(), ts, 0);
    uint32_t docs = ix.lookupDir(d + "/docs");
    ix.mtime[docs] = 12345;
    RescanStats s = sweep(ix, mu, opt, false);
    CHECK(s.added >= 4);
    CHECK(s.removed >= 2);
    CHECK(find(ix, d + "/docs/old.txt") == kNone);
    CHECK(find(ix, d + "/docs/keep.txt") == kNone);
    CHECK(find(ix, d + "/docs/kept.txt") != kNone);
    CHECK(find(ix, d + "/docs/sub/deep/file.bin") != kNone);
    // Deep sweep notices a size change inside an unchanged folder.
    t::writeFile(d + "/docs/new.txt", "longer content");
    RescanStats s2 = sweep(ix, mu, opt, true);
    CHECK(s2.updated >= 1);
    CHECK_EQ(ix.sizeOf(find(ix, d + "/docs/new.txt")), uint64_t(14));
    // Removing a whole folder kills its subtree.
    rmrf(d + "/docs/sub");
    std::unique_lock<std::shared_mutex> wl(mu);
    rescanDir(ix, ix.lookupDir(d + "/docs"), d + "/docs", opt);
    CHECK(find(ix, d + "/docs/sub/deep/file.bin") == kNone);
    wl.unlock();
    rmrf(d);
}

TEST(scanner_concurrent_search_while_scanning) {
    std::string d = t::tempDir("conc");
    for (int i = 0; i < 2000; ++i) t::writeFile(d + "/dir" + std::to_string(i % 40) + "/file" + std::to_string(i) + ".txt", "x");
    Index ix;
    std::shared_mutex mu;
    ScanOptions opt;
    opt.roots = {d};
    ScanProgress prog;
    std::atomic<bool> done{false};
    std::thread searcher([&] {
        Query q = parseQuery("file1", "/", 0);
        while (!done) {
            std::shared_lock<std::shared_mutex> rl(mu);
            runSearch(ix, q, SortKey::Relevance, false, 0, 50, 2);
        }
    });
    scanAll(ix, mu, opt, prog);
    done = true;
    searcher.join();
    Query q = parseQuery("file1999", "/", 0);
    CHECK_EQ(runSearch(ix, q, SortKey::Name, false, 0, 10, 2).total, uint64_t(1));
    rmrf(d);
}

TEST(content_search_finds_text) {
    std::string d = t::tempDir("content");
    t::writeFile(d + "/a.txt", "first line\nthe Secret word\nlast");
    t::writeFile(d + "/b.txt", "nothing here");
    t::writeFile(d + "/c.bin", std::string("bin\0ary secret", 14));
    t::writeFile(d + "/d.png", "secret");  // media types are skipped
    std::atomic<bool> cancel{false};
    std::vector<ContentHit> hits;
    contentSearch({d + "/a.txt", d + "/b.txt", d + "/c.bin", d + "/d.png"}, "secret", false, cancel,
                  [&](ContentHit&& h) { hits.push_back(h); });
    CHECK_EQ(hits.size(), size_t(1));
    if (!hits.empty()) {
        CHECK_EQ(hits[0].line, 2);
        CHECK(hits[0].snippet.find("Secret") != std::string::npos);
    }
    rmrf(d);
}

TEST(engine_explicit_root_beats_builtin_skip) {
    burrow::EngineConfig cfg;
    cfg.roots = {"/tmp/project"};
    burrow::ScanOptions o = burrow::scanOptionsFor(cfg);
    CHECK(!burrow::isExcluded("/tmp/project/src", o.excludes));
    CHECK(burrow::isExcluded("/proc/1", o.excludes));
    cfg.excludes = {"/tmp/project/build"};
    o = burrow::scanOptionsFor(cfg);
    CHECK(burrow::isExcluded("/tmp/project/build/x", o.excludes));
}
