// Edge cases found while hunting bugs in search and indexing: non-ASCII names, very deep folders,
// damaged snapshots, mass deletes in a big index, and live updates in folders made after startup.
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <shared_mutex>
#include <thread>

#include "index/engine.h"
#include "index/query.h"
#include "index/scanner.h"
#include "index/search.h"
#include "test.h"

using namespace burrow;

namespace {
void rmrf(const std::string& p) { std::system(("rm -rf '" + p + "'").c_str()); }

uint32_t findPath(const Index& ix, const std::string& path) {
    for (uint32_t i = 0; i < ix.count(); ++i)
        if (!ix.isDead(i) && ix.path(i) == path) return i;
    return kNone;
}

std::vector<uint32_t> hits(const Index& ix, const std::string& text) {
    Query q = parseQuery(text, "/home/u", 0);
    bindQuery(q, ix);
    std::vector<uint32_t> out;
    SearchResult r = runSearch(ix, q, SortKey::Name, false, 0, 100, 1);
    if (r.fuzzy) return out;  // exact matches only: the typo-tolerant pass must not hide a miss
    for (auto& h : r.hits) out.push_back(h.id);
    return out;
}

bool has(const std::vector<uint32_t>& v, uint32_t id) { return std::find(v.begin(), v.end(), id) != v.end(); }

// Polls the engine until `text` finds `path` or the timeout runs out.
bool engineFinds(Engine& e, const std::string& text, const std::string& path, int ms = 4000) {
    for (int waited = 0; waited < ms; waited += 50) {
        Page p = e.search(text, SortKey::Name, false, 0, 50, "");
        for (auto& r : p.rows)
            if (r.path == path) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return false;
}
}  // namespace

TEST(unicode_names_match_without_case) {
    Index ix;
    uint32_t root = ix.add("/home/u", kNone, 0, 0, kFlagDir | kFlagRoot);
    uint32_t dir = ix.add("Ünterlagen", root, 0, 0, kFlagDir);
    uint32_t aerger = ix.add("Ärger.txt", dir, 1, 0, 0);
    uint32_t privet = ix.add("ПРИВЕТ.doc", root, 1, 0, 0);
    uint32_t athens = ix.add("ΑΘΗΝΑ.png", root, 1, 0, 0);
    uint32_t cafe = ix.add("CAFÉ menu.md", root, 1, 0, 0);
    uint32_t lower = ix.add("résumé.pdf", root, 1, 0, 0);
    CHECK(has(hits(ix, "ärger"), aerger));
    CHECK(has(hits(ix, "привет"), privet));
    CHECK(has(hits(ix, "αθηνα"), athens));
    CHECK(has(hits(ix, "café"), cafe));
    CHECK(has(hits(ix, "RÉSUMÉ"), lower));      // upper-case query, lower-case name
    CHECK(has(hits(ix, "*ÄRGER*"), aerger));    // wildcards fold too
    CHECK(has(hits(ix, "path:ünterlagen ärger"), aerger));  // and path terms
    CHECK(!has(hits(ix, "case: ärger"), aerger));  // case: still means exact bytes
    CHECK_EQ(fold("ÄÖÜ ÀÉÎ ΣΩ АБВЁ Ā"), std::string("äöü àéî σω абвё ā"));
}

TEST(very_deep_folders_keep_full_paths) {
    // 300 levels: deeper than the old fixed 256-entry parent chain. Paths were cut off at the top,
    // so every sweep thought the folder had vanished and dropped it from the index.
    std::string d = t::tempDir("deep");
    std::string p = d;
    for (int i = 0; i < 300; ++i) {
        p += "/d";
        mkdir(p.c_str(), 0755);
    }
    t::writeFile(p + "/bottom.txt", "x");
    Index ix;
    std::shared_mutex mu;
    ScanOptions opt;
    opt.roots = {d};
    ScanProgress prog;
    scanAll(ix, mu, opt, prog);
    uint32_t bottom = kNone;
    for (uint32_t i = 0; i < ix.count(); ++i)
        if (ix.name(i) == "bottom.txt") bottom = i;
    CHECK(bottom != kNone);
    if (bottom != kNone) CHECK_EQ(ix.path(bottom), p + "/bottom.txt");
    sweep(ix, mu, opt, true);
    sweep(ix, mu, opt, true);
    CHECK(bottom != kNone && !ix.isDead(bottom));
    rmrf(d);
}

TEST(snapshot_with_bad_name_offsets_is_refused) {
    Index ix;
    uint32_t root = ix.add("/data", kNone, 0, 0, kFlagDir | kFlagRoot);
    ix.add("alpha", root, 1, 0, 0);
    ix.add("beta", root, 1, 0, 0);
    std::string dir = t::tempDir("snapbad");
    std::string err, file = dir + "/i.bin";
    CHECK(ix.save(file, err));
    // Layout: magic(8) dead(8) names(8 + n) nameOff(8 + 4*count)... Swap the offsets of "alpha" and "beta".
    std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary);
    size_t offPos = 16 + 8 + ix.names.size() + 8;
    uint32_t a = ix.nameOff[1], b = ix.nameOff[2];
    f.seekp(std::streamoff(offPos + 4));
    f.write(reinterpret_cast<const char*>(&b), 4);
    f.write(reinterpret_cast<const char*>(&a), 4);
    f.close();
    Index back;
    CHECK(!back.load(file, err));  // a name with a negative length would crash every search
    rmrf(dir);
}

TEST(deleting_many_folders_in_a_big_index_is_fast) {
    // Each removed folder used to walk the whole index once (folders x entries) while holding the
    // write lock, so searches froze for seconds after deleting a folder full of folders.
    std::string d = t::tempDir("massdel");
    for (int i = 0; i < 3000; ++i) mkdir((d + "/f" + std::to_string(i)).c_str(), 0755);
    t::writeFile(d + "/keep.txt", "k");
    Index ix;
    std::shared_mutex mu;
    ScanOptions opt;
    opt.roots = {d};
    ScanProgress prog;
    scanAll(ix, mu, opt, prog);
    uint32_t other = ix.add("/elsewhere", kNone, 0, 0, kFlagDir | kFlagRoot);
    for (int i = 0; i < 400000; ++i) ix.add("file" + std::to_string(i), other, 1, 0, 0);
    uint32_t keep = findPath(ix, d + "/keep.txt");
    for (int i = 0; i < 3000; ++i) rmdir((d + "/f" + std::to_string(i)).c_str());
    auto t0 = std::chrono::steady_clock::now();
    RescanStats s = rescanDir(ix, ix.lookupDir(d), d, opt);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("  rescan after deleting 3000 folders in a 403k index: %.1f ms\n", ms);
    CHECK_EQ(s.removed, uint64_t(3000));
    CHECK(ms < 300);
    CHECK(!ix.isDead(keep));
    CHECK(ix.lookupDir(d + "/f7") == kNone);
    CHECK_EQ(ix.liveCount(), size_t(1 + 1 + 1 + 400000));
    rmrf(d);
}

TEST(sweep_over_many_changed_folders_is_fast) {
    // A sweep that finds many changed folders (a git checkout, an unpacked archive) listed each
    // folder's children with a pass over the whole index: folders x entries again.
    std::string d = t::tempDir("masssweep");
    for (int i = 0; i < 2000; ++i) mkdir((d + "/f" + std::to_string(i)).c_str(), 0755);
    Index ix;
    std::shared_mutex mu;
    ScanOptions opt;
    opt.roots = {d};
    ScanProgress prog;
    scanAll(ix, mu, opt, prog);
    uint32_t other = ix.add("/elsewhere", kNone, 0, 0, kFlagDir | kFlagRoot);
    for (int i = 0; i < 400000; ++i) ix.add("file" + std::to_string(i), other, 1, 0, 0);
    for (int i = 0; i < 2000; ++i) {
        std::string f = d + "/f" + std::to_string(i);
        t::writeFile(f + "/new.txt", "n");
        ix.mtime[ix.lookupDir(f)] = 1;  // folder mtimes have 1 s resolution: force "changed"
    }
    auto t0 = std::chrono::steady_clock::now();
    RescanStats s = sweep(ix, mu, opt, false);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("  sweep with 2000 changed folders in a 402k index: %.1f ms\n", ms);
    CHECK_EQ(s.added, uint64_t(2000));
    CHECK(ms < 400);
    CHECK(findPath(ix, d + "/f1999/new.txt") != kNone);
    rmrf(d);
}

TEST(engine_live_updates_in_new_and_renamed_folders) {
    std::string home = t::tempDir("livehome");
    t::writeFile(home + "/start.txt", "s");
    const char* oldHome = std::getenv("HOME");
    std::string saved = oldHome ? oldHome : "";
    setenv("HOME", home.c_str(), 1);
    {
        EngineConfig cfg;
        cfg.roots = {home};
        cfg.snapshotFile = home + "/.snap.bin";
        cfg.sweepSeconds = 3600;  // only inotify may find the changes below
        cfg.deepSweepSeconds = 3600;
        Engine e(cfg);
        e.start();
        CHECK(engineFinds(e, "start.txt", home + "/start.txt"));
        // A folder made after startup, then a file inside it.
        mkdir((home + "/fresh").c_str(), 0755);
        CHECK(engineFinds(e, "fresh", home + "/fresh"));
        t::writeFile(home + "/fresh/inside.txt", "i");
        CHECK(engineFinds(e, "inside.txt", home + "/fresh/inside.txt"));
        // The same folder renamed, then a file added under its new name.
        rename((home + "/fresh").c_str(), (home + "/moved").c_str());
        CHECK(engineFinds(e, "moved", home + "/moved"));
        t::writeFile(home + "/moved/after.txt", "a");
        CHECK(engineFinds(e, "after.txt", home + "/moved/after.txt"));
        e.stop();
    }
    if (oldHome) setenv("HOME", saved.c_str(), 1);
    else unsetenv("HOME");
    rmrf(home);
}
