#include <sys/stat.h>
#include <unistd.h>

#include <cmath>
#include <cstdlib>
#include <string>

#include "fs/du.h"
#include "test.h"

using namespace burrow::fs;

namespace {
void rmrf(const std::string& p) { std::system(("rm -rf '" + p + "'").c_str()); }
void fill(const std::string& path, size_t n) { t::writeFile(path, std::string(n, 'x')); }

uint32_t gray(const DuTree&, uint32_t, void*) { return 0x808080; }
}  // namespace

TEST(du_scan_sizes_order_types) {
    std::string root = t::tempDir("du");
    mkdir((root + "/big").c_str(), 0755);
    mkdir((root + "/big/deep").c_str(), 0755);
    mkdir((root + "/small").c_str(), 0755);
    mkdir((root + "/empty").c_str(), 0755);
    fill(root + "/big/a.iso", 50000);
    fill(root + "/big/deep/b.ISO", 30000);
    fill(root + "/big/deep/c.txt", 1000);
    fill(root + "/small/d.txt", 2000);
    fill(root + "/e", 500);
    // A hard link must not count twice.
    CHECK(link((root + "/big/a.iso").c_str(), (root + "/big/a-link.iso").c_str()) == 0);
    auto s = DuScan::start(root);
    s->wait();
    CHECK(s->done);
    CHECK(s->error.empty());
    const DuTree& t = s->tree;
    CHECK_EQ(t.nodes[0].size, uint64_t(50000 + 30000 + 1000 + 2000 + 500));
    CHECK_EQ(t.nodes[0].files, uint32_t(6));
    CHECK_EQ(t.nodes[0].folders, uint32_t(4));
    // Biggest first.
    CHECK_EQ(std::string(t.name(t.child(0, 0))), std::string("big"));
    CHECK_EQ(t.nodes[t.child(0, 0)].size, uint64_t(81000));
    uint32_t deep = t.find(root + "/big/deep");
    CHECK(deep != kNoNode);
    CHECK_EQ(t.nodes[deep].size, uint64_t(31000));
    CHECK_EQ(t.path(deep), root + "/big/deep");
    CHECK_EQ(t.depth(deep), 2);
    CHECK(t.find(root + "/nope") == kNoNode);
    // Types: iso (two files, case folded) is the biggest.
    CHECK(!t.exts.empty());
    CHECK_EQ(t.exts[0].ext, std::string("iso"));
    CHECK_EQ(t.exts[0].bytes, uint64_t(80000));
    CHECK_EQ(t.exts[0].files, uint32_t(3));  // a.iso, b.ISO and the 0-byte second link
    uint32_t c = t.find(root + "/big/deep/c.txt");
    CHECK(c != kNoNode && t.exts[t.nodes[c].ext].ext == "txt");
    rmrf(root);
}

TEST(du_remove_updates_parents) {
    std::string root = t::tempDir("du-rm");
    mkdir((root + "/x").c_str(), 0755);
    mkdir((root + "/y").c_str(), 0755);
    fill(root + "/x/1.bin", 9000);
    fill(root + "/y/2.bin", 4000);
    fill(root + "/y/3.bin", 3000);
    auto s = DuScan::start(root);
    s->wait();
    DuTree& t = s->tree;
    uint32_t x = t.find(root + "/x");
    CHECK_EQ(t.child(0, 0), x);
    t.remove(t.find(root + "/x/1.bin"));
    CHECK_EQ(t.nodes[0].size, uint64_t(7000));
    CHECK_EQ(t.nodes[x].size, uint64_t(0));
    CHECK_EQ(t.nodes[x].childCount, uint32_t(0));
    // y is now the biggest child.
    CHECK_EQ(std::string(t.name(t.child(0, 0))), std::string("y"));
    CHECK_EQ(t.exts[0].bytes, uint64_t(7000));
    rmrf(root);
}

TEST(du_missing_root) {
    auto s = DuScan::start("/definitely/not/here");
    s->wait();
    CHECK(s->done);
    CHECK(!s->error.empty());
}

TEST(du_squarify_fills_box) {
    std::vector<double> sizes = {6, 6, 4, 3, 2, 2, 1};
    Box b{0, 0, 6, 4};
    auto r = squarify(sizes, b);
    CHECK_EQ(r.size(), sizes.size());
    double total = 0;
    for (size_t i = 0; i < r.size(); ++i) {
        double a = (r[i].x1 - r[i].x0) * (r[i].y1 - r[i].y0);
        total += a;
        CHECK(std::fabs(a - sizes[i]) < 1e-6);  // area is proportional (24 units in a 6x4 box)
        CHECK(r[i].x0 >= -1e-9 && r[i].y0 >= -1e-9 && r[i].x1 <= 6 + 1e-9 && r[i].y1 <= 4 + 1e-9);
        double w = r[i].x1 - r[i].x0, h = r[i].y1 - r[i].y0;
        CHECK(std::max(w / h, h / w) < 4.0);  // squarified: no slivers on this input
    }
    CHECK(std::fabs(total - 24) < 1e-6);
}

TEST(du_treemap_layout_and_render) {
    std::string root = t::tempDir("du-map");
    mkdir((root + "/a").c_str(), 0755);
    for (int i = 0; i < 30; ++i) fill(root + "/a/f" + std::to_string(i), size_t(1000 + i * 300));
    fill(root + "/b.bin", 20000);
    auto s = DuScan::start(root);
    s->wait();
    const DuTree& t = s->tree;
    auto rects = layoutTreemap(t, 0, 0, 0, 200, 100);
    CHECK(!rects.empty());
    CHECK_EQ(rects[0].node, uint32_t(0));
    // Leaves tile the whole box.
    double leafArea = 0;
    for (size_t k = 0; k < rects.size(); ++k) {
        bool leaf = k + 1 >= rects.size() || rects[k + 1].depth <= rects[k].depth;
        if (leaf) leafArea += double(rects[k].x1 - rects[k].x0) * double(rects[k].y1 - rects[k].y0);
    }
    CHECK(std::fabs(leafArea - 20000.0) < 1.0);
    std::vector<uint8_t> px(200 * 100 * 4);
    renderCushions(t, rects, 200, 100, px.data(), gray, nullptr, 0x000000);
    // Cushions: lit near the top-left of a block, darker at its edges; never left at the background.
    int black = 0;
    for (size_t i = 0; i < px.size(); i += 4) black += px[i] == 0 && px[i + 1] == 0 && px[i + 2] == 0;
    CHECK(black < 50);
    rmrf(root);
}
