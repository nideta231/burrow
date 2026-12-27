#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <thread>

#include "fs/archive.h"
#include "fs/dir.h"
#include "fs/fmt.h"
#include "fs/launch.h"
#include "fs/mime.h"
#include "fs/ops.h"
#include "fs/trash.h"
#include "test.h"

using namespace burrow::fs;

namespace {
void rmrf(const std::string& p) { std::system(("rm -rf '" + p + "'").c_str()); }
std::string slurp(const std::string& p) {
    std::ifstream in(p);
    return std::string((std::istreambuf_iterator<char>(in)), {});
}
void waitJob(const std::shared_ptr<Job>& j) {
    for (int i = 0; i < 500; ++i) {
        JobState s = j->state;
        if (s == JobState::Done || s == JobState::Failed || s == JobState::Cancelled) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}
}  // namespace

TEST(fmt_paths) {
    CHECK_EQ(parentPath("/a/b/c"), std::string("/a/b"));
    CHECK_EQ(parentPath("/a"), std::string("/"));
    CHECK_EQ(baseName("/a/b.txt"), std::string("b.txt"));
    CHECK_EQ(baseName("/a/b/"), std::string("b"));
    CHECK_EQ(extensionOf("Photo.JPG"), std::string("jpg"));
    CHECK_EQ(stemOf("x.tar.gz"), std::string("x"));
    CHECK_EQ(normalizePath("~/a/../b/./c/", "/home/me"), std::string("/home/me/b/c"));
    CHECK_EQ(tildePath("/home/me/x", "/home/me"), std::string("~/x"));
    CHECK_EQ(pathParts("/a/b").size(), size_t(3));
    CHECK(isUnderPath("/a/b/c", "/a/b"));
    CHECK(!isUnderPath("/a/bc", "/a/b"));
    CHECK_EQ(fromFileUri(toFileUri("/tmp/a b#%.txt")), std::string("/tmp/a b#%.txt"));
    CHECK_EQ(formatBytes(1536), std::string("1.5 KB"));
    CHECK_EQ(formatCount(1234567), std::string("1,234,567"));
    CHECK_EQ(permissionString(0755), std::string("rwxr-xr-x"));
}

TEST(fmt_natural_sort_and_unique_names) {
    CHECK(naturalCompare("file2", "file10") < 0);
    CHECK(naturalCompare("File", "file") != 0);
    std::string d = t::tempDir("uniq");
    t::writeFile(d + "/report.pdf", "x");
    CHECK_EQ(uniqueName(d, "report.pdf"), std::string("report (2).pdf"));
    t::writeFile(d + "/report (2).pdf", "x");
    CHECK_EQ(uniqueName(d, "report (2).pdf"), std::string("report (3).pdf"));
    CHECK_EQ(uniqueName(d, "fresh.txt"), std::string("fresh.txt"));
    rmrf(d);
}

TEST(dir_listing_and_sorting) {
    std::string d = t::tempDir("list");
    t::writeFile(d + "/b10.txt", "1234");
    t::writeFile(d + "/b2.txt", "1");
    t::writeFile(d + "/.hidden", "");
    mkdir((d + "/zfolder").c_str(), 0755);
    symlink("nowhere", (d + "/broken").c_str());
    Listing l;
    CHECK(listDir(d, l));
    CHECK_EQ(l.entries.size(), size_t(5));
    sortEntries(l.entries, SortField::Name, false, true);
    CHECK_EQ(l.entries[0].name, std::string("zfolder"));
    CHECK_EQ(l.entries[1].name, std::string(".hidden"));
    bool sawBroken = false;
    for (auto& e : l.entries)
        if (e.name == "broken") sawBroken = e.broken && e.link;
    CHECK(sawBroken);
    sortEntries(l.entries, SortField::Size, true, false);
    auto pos = [&](const char* n) {
        for (size_t i = 0; i < l.entries.size(); ++i)
            if (l.entries[i].name == n) return i;
        return size_t(99);
    };
    CHECK(pos("b10.txt") < pos("b2.txt"));  // 4 bytes before 1 byte
    Listing missing;
    CHECK(!listDir(d + "/nope", missing));
    CHECK(!missing.errorText.empty());
    rmrf(d);
}

TEST(mime_and_kinds) {
    CHECK(kindFor("a.PNG", false) == FileKind::Image);
    CHECK(kindFor("a", true) == FileKind::Folder);
    CHECK(kindFor("main.rs", false) == FileKind::Code);
    std::string m = mimeForName("doc.pdf");
    CHECK(m.empty() || m == "application/pdf");  // empty only on systems without shared-mime-info
    DesktopApp app;
    app.exec = "okular --unique %U";
    auto argv = buildExecArgs(app, {"/tmp/a b.pdf"});
    CHECK_EQ(argv.size(), size_t(3));
    CHECK_EQ(argv[2], std::string("file:///tmp/a%20b.pdf"));
    app.exec = "\"/opt/My App/run\" %f";
    argv = buildExecArgs(app, {"/x"});
    CHECK_EQ(argv[0], std::string("/opt/My App/run"));
    app.exec = "viewer";
    argv = buildExecArgs(app, {"/x", "/y"});
    CHECK_EQ(argv.size(), size_t(3));
}

TEST(trash_roundtrip) {
    std::string d = t::tempDir("trash");
    std::string fakeHome = d + "/home";
    setenv("XDG_DATA_HOME", (fakeHome + "/.local/share").c_str(), 1);
    t::writeFile(d + "/work/report.txt", "hello");
    TrashItem item;
    std::string err;
    CHECK(trashPath(d + "/work/report.txt", item, err));
    CHECK(!exists(d + "/work/report.txt"));
    CHECK(exists(item.trashedPath));
    std::string info = slurp(item.infoPath);
    CHECK(info.find("[Trash Info]") != std::string::npos);
    CHECK(info.find("DeletionDate=") != std::string::npos);
    auto list = listTrash();
    bool found = false;
    for (auto& it : list)
        if (it.originalPath == d + "/work/report.txt") found = true;
    CHECK(found);
    // A new file took the old place: restore must not overwrite it.
    t::writeFile(d + "/work/report.txt", "new");
    std::string to;
    CHECK(restoreItem(item, to, err));
    CHECK_EQ(to, d + "/work/report (2).txt");
    CHECK_EQ(slurp(to), std::string("hello"));
    CHECK(!exists(item.infoPath));
    // Same name twice in the trash gets distinct slots.
    TrashItem a, b;
    t::writeFile(d + "/x/same", "1");
    CHECK(trashPath(d + "/x/same", a, err));
    t::writeFile(d + "/x/same", "2");
    CHECK(trashPath(d + "/x/same", b, err));
    CHECK(a.trashedPath != b.trashedPath);
    CHECK(emptyTrash(err));
    CHECK(!exists(a.trashedPath) && !exists(b.trashedPath));
    unsetenv("XDG_DATA_HOME");
    rmrf(d);
}

namespace {
std::shared_ptr<Job> replaceJob(JobRunner& r, JobKind kind, const std::string& src, const std::string& dest) {
    auto j = r.start(kind, {src}, dest);
    for (int i = 0; i < 200 && j->state != JobState::AskConflict; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(j->state == JobState::AskConflict);
    j->answerConflict(Resolution::Replace, false);
    waitJob(j);
    return j;
}
}  // namespace

TEST(ops_merge_keeps_replaced_files) {
    for (JobKind kind : {JobKind::Copy, JobKind::Move}) {
        std::string d = t::tempDir("merge");
        setenv("XDG_DATA_HOME", (d + "/data").c_str(), 1);
        t::writeFile(d + "/from/docs/a.txt", "new");
        t::writeFile(d + "/from/docs/sub/b.txt", "new b");
        t::writeFile(d + "/from/docs/fresh/c.txt", "c");
        t::writeFile(d + "/to/docs/a.txt", "old");
        t::writeFile(d + "/to/docs/sub/b.txt", "old b");
        t::writeFile(d + "/to/docs/mine.txt", "mine");
        JobRunner r;
        auto j = replaceJob(r, kind, d + "/from/docs", d + "/to");
        CHECK(j->state == JobState::Done);
        CHECK_EQ(slurp(d + "/to/docs/a.txt"), std::string("new"));
        CHECK_EQ(slurp(d + "/to/docs/sub/b.txt"), std::string("new b"));
        CHECK_EQ(slurp(d + "/to/docs/fresh/c.txt"), std::string("c"));
        CHECK_EQ(slurp(d + "/to/docs/mine.txt"), std::string("mine"));
        CHECK(exists(d + "/from/docs") == (kind == JobKind::Copy));
        CHECK_EQ(j->trashed.size(), size_t(2));
        for (auto& ti : j->trashed) CHECK(slurp(ti.trashedPath).substr(0, 3) == "old");
        // Undo brings the old files back, and leaves alone what the merge did not touch.
        std::string err;
        CHECK_EQ(undoTransfer(kind, j->undo, j->trashed, err), size_t(3));
        CHECK(err.empty());
        CHECK_EQ(slurp(d + "/to/docs/a.txt"), std::string("old"));
        CHECK_EQ(slurp(d + "/to/docs/sub/b.txt"), std::string("old b"));
        CHECK_EQ(slurp(d + "/to/docs/mine.txt"), std::string("mine"));
        CHECK(!exists(d + "/to/docs/fresh"));
        CHECK_EQ(slurp(d + "/from/docs/a.txt"), std::string("new"));
        CHECK_EQ(slurp(d + "/from/docs/sub/b.txt"), std::string("new b"));
        CHECK_EQ(slurp(d + "/from/docs/fresh/c.txt"), std::string("c"));
        unsetenv("XDG_DATA_HOME");
        rmrf(d);
    }
}

TEST(ops_merge_file_against_folder_keeps_both) {
    std::string d = t::tempDir("mergekind");
    setenv("XDG_DATA_HOME", (d + "/data").c_str(), 1);
    t::writeFile(d + "/from/docs/x", "file");
    t::writeFile(d + "/to/docs/x/inside.txt", "inside");
    JobRunner r;
    auto j = replaceJob(r, JobKind::Move, d + "/from/docs", d + "/to");
    CHECK(j->state == JobState::Failed);
    CHECK_EQ(slurp(d + "/from/docs/x"), std::string("file"));
    CHECK_EQ(slurp(d + "/to/docs/x/inside.txt"), std::string("inside"));
    unsetenv("XDG_DATA_HOME");
    rmrf(d);
}

TEST(ops_undo_replace_restores_old_file) {
    for (JobKind kind : {JobKind::Copy, JobKind::Move}) {
        std::string d = t::tempDir("replace");
        setenv("XDG_DATA_HOME", (d + "/data").c_str(), 1);
        t::writeFile(d + "/from/a.txt", "new");
        t::writeFile(d + "/to/a.txt", "old");
        JobRunner r;
        auto j = replaceJob(r, kind, d + "/from/a.txt", d + "/to");
        CHECK_EQ(slurp(d + "/to/a.txt"), std::string("new"));
        std::string err;
        CHECK_EQ(undoTransfer(kind, j->undo, j->trashed, err), size_t(1));
        CHECK_EQ(slurp(d + "/to/a.txt"), std::string("old"));
        CHECK_EQ(slurp(d + "/from/a.txt"), std::string("new"));
        unsetenv("XDG_DATA_HOME");
        rmrf(d);
    }
}

TEST(ops_copy_move_conflicts) {
    std::string d = t::tempDir("ops");
    t::writeFile(d + "/src/a.txt", "AAA");
    t::writeFile(d + "/src/sub/b.txt", "BB");
    symlink("a.txt", (d + "/src/link").c_str());
    mkdir((d + "/dst").c_str(), 0755);
    JobRunner r;
    auto j = r.start(JobKind::Copy, {d + "/src"}, d + "/dst");
    waitJob(j);
    CHECK(j->state == JobState::Done);
    CHECK_EQ(slurp(d + "/dst/src/sub/b.txt"), std::string("BB"));
    char buf[64] = {0};
    CHECK(readlink((d + "/dst/src/link").c_str(), buf, sizeof buf) > 0 && std::string(buf) == "a.txt");
    CHECK_EQ(j->bytesDone.load(), j->bytesTotal.load());
    // Copy again: conflict -> Keep both.
    auto j2 = r.start(JobKind::Copy, {d + "/src/a.txt"}, d + "/dst/src");
    for (int i = 0; i < 200 && j2->state != JobState::AskConflict; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(j2->state == JobState::AskConflict);
    j2->answerConflict(Resolution::KeepBoth, false);
    waitJob(j2);
    CHECK(exists(d + "/dst/src/a (2).txt"));
    // Paste in the same folder never asks: it makes a copy with a new name.
    auto j3 = r.start(JobKind::Copy, {d + "/src/a.txt"}, d + "/src");
    waitJob(j3);
    CHECK(exists(d + "/src/a (2).txt"));
    // Move a folder, and refuse to move a folder into itself.
    auto j4 = r.start(JobKind::Move, {d + "/src/sub"}, d + "/dst");
    waitJob(j4);
    CHECK(exists(d + "/dst/sub/b.txt") && !exists(d + "/src/sub"));
    std::string err;
    CHECK(!moveTree(d + "/dst", d + "/dst/sub/inside", nullptr, err));
    // Rename refuses to overwrite.
    CHECK(!renamePath(d + "/src/a.txt", d + "/src/a (2).txt", err));
    CHECK(renamePath(d + "/src/a.txt", d + "/src/A.txt", err));
    rmrf(d);
}

TEST(ops_cancel_stops_copy) {
    std::string d = t::tempDir("cancel");
    t::writeFile(d + "/big.bin", std::string(32 << 20, 'x'));
    mkdir((d + "/out").c_str(), 0755);
    JobRunner r;
    auto j = r.start(JobKind::Copy, {d + "/big.bin"}, d + "/out");
    j->cancel = true;
    waitJob(j);
    CHECK(j->state == JobState::Cancelled);
    rmrf(d);
}

TEST(archive_roundtrip) {
    if (archiveFormats().empty()) return;  // no archive tools on this machine
    std::string d = t::tempDir("arc");
    t::writeFile(d + "/photos/one.txt", "1");
    t::writeFile(d + "/photos/two.txt", "2");
    std::string err, out;
    std::string target = d + "/photos." + archiveFormats()[0];
    CHECK(compressPaths({d + "/photos"}, target, nullptr, err));
    CHECK(exists(target));
    mkdir((d + "/x").c_str(), 0755);
    CHECK(extractArchive(target, d + "/x", out, nullptr, err));
    CHECK_EQ(out, d + "/x/photos");  // single top folder is not nested twice
    CHECK_EQ(slurp(d + "/x/photos/two.txt"), std::string("2"));
    rmrf(d);
}
