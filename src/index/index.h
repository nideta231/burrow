// The name index: every file and folder on the indexed drives, packed tightly in memory.
//
// Layout is "struct of arrays", one slot per entry, append-only:
//   names    one arena of NUL-terminated file names (no paths)
//   nameOff  where each entry's name starts in the arena
//   parent   the folder entry it lives in (kNone for a root)
//   size     bytes (files) / 0 (folders); 32-bit, files over 4 GB keep the exact size in `bigSize`
//   mtime    modification time, seconds since the epoch (32-bit, good until 2106)
//   flags    dir / hidden / symlink / dead
// Full paths are never stored; they are rebuilt by walking `parent`. That keeps a
// million entries at roughly 40 MB (measured: 918,876 entries = 36 MB).
//
// Deletes and renames leave a dead slot ("tombstone"); compact() squeezes them out.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace burrow {

enum EntryFlag : uint8_t {
    kFlagDir = 1,
    kFlagHidden = 2,   // the name or any parent starts with '.'
    kFlagLink = 4,     // symbolic link (never followed)
    kFlagDead = 8,     // removed; skipped by searches until compact()
    kFlagRoot = 16,    // an indexed root ("/", "/home", a USB drive...)
    kFlagSkip = 32,    // folder kept, contents not indexed (node_modules, .git, caches)
};

constexpr uint32_t kNone = 0xffffffffu;

struct Index {
    std::vector<char> names;
    std::vector<uint32_t> nameOff;
    std::vector<uint32_t> parent;
    std::vector<uint32_t> size;
    std::unordered_map<uint32_t, uint64_t> bigSize;  // entries >= 4 GiB
    std::vector<uint32_t> mtime;
    std::vector<uint8_t> flags;
    size_t dead = 0;

    size_t count() const { return nameOff.size(); }
    size_t liveCount() const { return count() - dead; }
    bool isDir(uint32_t id) const { return flags[id] & kFlagDir; }
    bool isDead(uint32_t id) const { return flags[id] & kFlagDead; }
    uint64_t sizeOf(uint32_t id) const {
        if (size[id] != 0xffffffffu) return size[id];
        auto it = bigSize.find(id);
        return it == bigSize.end() ? 0xffffffffu : it->second;
    }
    void setSize(uint32_t id, uint64_t v) {
        if (v >= 0xffffffffull) {
            size[id] = 0xffffffffu;
            bigSize[id] = v;
        } else {
            size[id] = uint32_t(v);
            if (!bigSize.empty()) bigSize.erase(id);
        }
    }

    std::string_view name(uint32_t id) const {
        const char* p = names.data() + nameOff[id];
        size_t end = id + 1 < nameOff.size() ? nameOff[id + 1] - 1 : names.size() - 1;
        return {p, end - nameOff[id]};
    }

    // Appends one entry and returns its id. The caller keeps `parent` valid.
    uint32_t add(std::string_view name, uint32_t parent, uint64_t size, uint32_t mtime, uint8_t flags);
    void kill(uint32_t id);  // marks one entry dead (not its children: see killTree)
    void killTree(uint32_t id);  // marks a folder and everything under it dead
    void killTrees(const std::vector<uint32_t>& ids);  // the same for many folders, in one pass

    // "/home/nath/Documents/report.pdf". Roots carry their full path as their name.
    std::string path(uint32_t id) const;
    void appendPath(uint32_t id, std::string& out) const;
    int depth(uint32_t id) const;
    bool isUnder(uint32_t id, uint32_t ancestor) const;

    // Folder lookup by full path (uses the folder hash map; rebuilt by rebuildDirMap()).
    uint32_t lookupDir(std::string_view absPath) const;
    uint32_t childDir(uint32_t parent, std::string_view name) const;
    void rebuildDirMap();
    void noteDir(uint32_t id);
    // Every live child of a folder. O(entries) but only ~1 ms per million: used by rescans only.
    std::vector<uint32_t> children(uint32_t parent) const;
    std::vector<uint32_t> roots() const;

    // Drops dead entries and renumbers; returns how many were removed.
    size_t compact();
    void shrink();  // releases spare vector capacity after a big scan
    size_t memoryBytes() const;
    void clear();

    // Binary snapshot in ~/.cache/burrow/index.bin so startup is instant.
    bool save(const std::string& file, std::string& err) const;
    bool load(const std::string& file, std::string& err);

    std::unordered_map<uint64_t, uint32_t> dirMap;  // hash(parent, name) -> folder id
};

uint64_t dirKey(uint32_t parent, std::string_view name);

}  // namespace burrow
