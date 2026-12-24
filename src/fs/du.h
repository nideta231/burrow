// Disk usage analysis (the WinDirStat / KDirStat idea): scan one folder tree in parallel, keep every
// file and folder with its size, roll sizes up to the folders, list space per file type, and lay the
// tree out as a squarified cushion treemap. No UI here: the window draws it (src/app/usage.cpp),
// `burrow du` prints it.
#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace burrow::fs {

constexpr uint32_t kNoNode = 0xFFFFFFFFu;

struct DuNode {
    uint32_t parent = kNoNode;
    uint32_t nameOff = 0;      // block << 20 | offset into DuTree::nameChunks
    uint32_t firstChild = kNoNode, childCount = 0;  // children are contiguous in DuTree::order, biggest first
    uint64_t size = 0;         // files: own size; folders: whole subtree
    uint32_t files = 0;        // files in the subtree (1 for a file)
    uint32_t folders = 0;      // folders in the subtree, not counting itself
    uint32_t mtime = 0;        // seconds; files: own; folders: newest in the subtree (40-byte node)
    uint16_t ext = 0;          // files: index into DuTree::exts (unused for folders)
    uint8_t dir = 0, link = 0, error = 0, removed = 0;
};

struct DuExt {
    std::string ext;           // lower case, without the dot ("" = no extension)
    uint64_t bytes = 0;
    uint32_t files = 0;
};

// The finished tree. Node 0 is the scanned folder.
struct DuTree {
    std::string rootPath;
    // Chunked storage: a scan of millions of entries never copies everything to grow (a vector's
    // doubling held old + new arrays at once and set the peak memory).
    std::deque<DuNode> nodes;
    std::vector<std::unique_ptr<char[]>> nameChunks;  // 1 MB blocks of NUL-ended names
    uint32_t nameUsed = 0;                             // bytes used in the last block
    std::vector<uint32_t> order;   // child lists: order[firstChild .. firstChild + childCount)
    std::vector<DuExt> exts;       // per file type, biggest first at scan time (DuNode::ext indexes it)
    uint32_t errors = 0;           // folders that could not be read

    const char* name(uint32_t n) const {
        uint32_t off = nodes[n].nameOff;
        return nameChunks[off >> 20].get() + (off & 0xFFFFF);
    }
    uint32_t addName(const char* s, size_t len);  // returns the nameOff for a node
    uint32_t child(uint32_t n, uint32_t i) const { return order[nodes[n].firstChild + i]; }
    std::string path(uint32_t n) const;
    int depth(uint32_t n) const;
    // The node for an absolute path inside the tree, or kNoNode.
    uint32_t find(const std::string& path) const;
    // Marks a node gone (moved to the Trash / deleted) and takes its size out of every parent.
    void remove(uint32_t n);
};

struct DuOptions {
    bool oneFileSystem = true;   // like `du -x`: do not cross into other mounts
    int threads = 0;             // 0 = hardware threads, at most 8
};

// A running or finished scan. Start it, poll `done`, then read `tree` (only once done).
class DuScan {
public:
    static std::shared_ptr<DuScan> start(const std::string& root, const DuOptions& o = {});
    ~DuScan();
    void cancel();
    void wait();

    std::atomic<bool> done{false}, cancelled{false};
    std::atomic<uint64_t> files{0}, folders{0}, bytes{0};
    double startedAt = 0, seconds = 0;
    std::string error;           // the root itself could not be read
    DuTree tree;
    std::string current() const;  // folder being read right now (progress line)

private:
    void run(std::string root, DuOptions o);
    std::thread thread_;
    mutable std::mutex curMu_;
    std::string current_;
    friend struct DuWorker;
};

// One rectangle of a treemap (pixels). Folders and files both get one; files are the leaves.
struct TreemapRect {
    uint32_t node;               // a "smaller items" block carries its folder's node (and is a leaf)
    float x0, y0, x1, y1;
    float s[4];                  // cushion surface coefficients (x: s0, s1; y: s2, s3)
    uint16_t depth;
};

// Squarified layout (Bruls, Huizing, van Wijk 2000) of `root`'s subtree into [x0,x1)x[y0,y1),
// with van Wijk & van de Wetering cushion ridges added per level. Rectangles smaller than
// minPx on a side are not split further. Order: parents before their children.
std::vector<TreemapRect> layoutTreemap(const DuTree& t, uint32_t root, float x0, float y0, float x1, float y1,
                                       float minPx = 2.0f);

// Shades the leaves into an RGBA image (w*h*4). colorOf(node) gives the base colour 0xRRGGBB.
// dimmed(node) true draws it at a fraction of its brightness (type highlight).
void renderCushions(const DuTree& t, const std::vector<TreemapRect>& rects, int w, int h, uint8_t* rgba,
                    uint32_t (*colorOf)(const DuTree&, uint32_t, void*), void* user, uint32_t bg);

// Pure layout helper, exposed for tests: splits `sizes` (biggest first, > 0) into rows inside the box.
// Returns one rect per size, in the same order.
struct Box {
    double x0, y0, x1, y1;
};
std::vector<Box> squarify(const std::vector<double>& sizes, Box box);

}  // namespace burrow::fs
