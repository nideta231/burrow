#include <unistd.h>

#include "index/index.h"
#include "index/service.h"
#include "test.h"

using namespace burrow;

namespace {
// /data -> docs/{report.pdf, Notes.txt}, pics/{cat.png}
Index sample(uint32_t& docs, uint32_t& report) {
    Index ix;
    uint32_t root = ix.add("/data", kNone, 0, 0, kFlagDir | kFlagRoot);
    docs = ix.add("docs", root, 0, 100, kFlagDir);
    uint32_t pics = ix.add("pics", root, 0, 100, kFlagDir);
    report = ix.add("report.pdf", docs, 2048, 1000, 0);
    ix.add("Notes.txt", docs, 10, 1000, 0);
    ix.add("cat.png", pics, 4096, 1000, 0);
    return ix;
}
}  // namespace

TEST(index_paths_and_lookup) {
    uint32_t docs, report;
    Index ix = sample(docs, report);
    CHECK_EQ(ix.count(), size_t(6));
    CHECK_EQ(ix.path(report), std::string("/data/docs/report.pdf"));
    CHECK_EQ(std::string(ix.name(report)), std::string("report.pdf"));
    CHECK_EQ(ix.lookupDir("/data/docs"), docs);
    CHECK_EQ(ix.lookupDir("/data/docs/"), docs);
    CHECK_EQ(ix.lookupDir("/data/nope"), kNone);
    CHECK_EQ(ix.lookupDir("/elsewhere"), kNone);
    CHECK(ix.isUnder(report, docs));
    CHECK_EQ(ix.depth(report), 2);
    CHECK_EQ(ix.children(docs).size(), size_t(2));
}

TEST(index_root_slash_paths) {
    Index ix;
    uint32_t root = ix.add("/", kNone, 0, 0, kFlagDir | kFlagRoot);
    uint32_t usr = ix.add("usr", root, 0, 0, kFlagDir);
    uint32_t f = ix.add("ls", usr, 1, 0, 0);
    CHECK_EQ(ix.path(f), std::string("/usr/ls"));
    CHECK_EQ(ix.lookupDir("/usr"), usr);
    CHECK_EQ(ix.lookupDir("/"), root);
}

TEST(index_kill_tree_and_compact) {
    uint32_t docs, report;
    Index ix = sample(docs, report);
    ix.killTree(docs);
    CHECK_EQ(ix.dead, size_t(3));
    CHECK_EQ(ix.liveCount(), size_t(3));
    CHECK_EQ(ix.lookupDir("/data/docs"), kNone);
    size_t removed = ix.compact();
    CHECK_EQ(removed, size_t(3));
    CHECK_EQ(ix.count(), size_t(3));
    uint32_t pics = ix.lookupDir("/data/pics");
    CHECK(pics != kNone);
    CHECK_EQ(ix.path(ix.children(pics)[0]), std::string("/data/pics/cat.png"));
}

TEST(index_snapshot_roundtrip) {
    uint32_t docs, report;
    Index ix = sample(docs, report);
    ix.kill(report);
    std::string dir = t::tempDir("snap");
    std::string err;
    CHECK(ix.save(dir + "/i.bin", err));
    Index back;
    CHECK(back.load(dir + "/i.bin", err));
    CHECK_EQ(back.count(), ix.count());
    CHECK_EQ(back.dead, size_t(1));
    CHECK_EQ(back.path(5), std::string("/data/pics/cat.png"));
    CHECK_EQ(back.lookupDir("/data/docs"), docs);
    // A damaged file is refused, not half-loaded.
    t::writeFile(dir + "/bad.bin", "BRWIDX01garbage");
    Index bad;
    CHECK(!bad.load(dir + "/bad.bin", err));
    unlink((dir + "/i.bin").c_str());
    unlink((dir + "/bad.bin").c_str());
    rmdir(dir.c_str());
}

TEST(service_escaping) {
    std::string tricky = "a\tb\nc\\d";
    CHECK_EQ(unescapeField(escapeField(tricky)), tricky);
    CHECK(escapeField(tricky).find('\n') == std::string::npos);
    CHECK(escapeField(tricky).find('\t') == std::string::npos);
}
