// Fills the index from disk: a parallel first scan, then cheap per-folder rescans.
#pragma once

#include <atomic>
#include <cstdint>
#include <shared_mutex>
#include <string>
#include <vector>

#include "index/index.h"

namespace burrow {

struct ScanOptions {
    std::vector<std::string> roots;         // absolute paths; empty = defaultRoots()
    std::vector<std::string> excludes;      // absolute path prefixes that are skipped
    std::vector<std::string> excludeNames;  // folder names skipped anywhere ("node_modules", ".git")
    int threads = 0;                        // 0 = number of CPU cores (max 8)
};

// Folder names that hold machine-generated files nobody searches by name: dependency trees,
// VCS internals, build caches. The folder itself stays in the index; its contents do not.
std::vector<std::string> defaultExcludeNames();
// Home-relative caches and package stores (~/.cache, ~/.npm, ~/.cargo/registry, Trash...).
std::vector<std::string> defaultHomeExcludes(const std::string& home);

struct ScanProgress {
    std::atomic<uint64_t> entries{0};
    std::atomic<uint64_t> dirs{0};
    std::atomic<bool> cancel{false};
    std::atomic<bool> running{false};
};

// What gets indexed by default: your home folder plus every mounted data drive (/mnt, /media,
// /run/media, a second disk under home...). With includeSystem, "/" and the other system
// mounts too. Pseudo and network filesystems (proc, tmpfs, overlay, nfs...) never.
std::vector<std::string> defaultRoots(bool includeSystem = false);
std::vector<std::string> defaultExcludes();
bool isExcluded(const std::string& path, const std::vector<std::string>& excludes);

// Scans every root into `ix`, which may already be visible to searches: entries are added
// one folder at a time under a unique lock on `mu`.
void scanAll(Index& ix, std::shared_mutex& mu, const ScanOptions& opt, ScanProgress& prog);

struct RescanStats {
    uint64_t added = 0, removed = 0, updated = 0;
};

// Brings one folder's direct children in line with the disk; new subfolders are scanned
// fully. Caller holds a unique lock on the index.
RescanStats rescanDir(Index& ix, uint32_t dir, const std::string& path, const ScanOptions& opt);

// Walks every folder and rescans those whose mtime moved (files added, removed, renamed).
// `deep` also re-stats every file so size/date edits inside unchanged folders are caught.
RescanStats sweep(Index& ix, std::shared_mutex& mu, const ScanOptions& opt, bool deep,
                  const std::atomic<bool>* cancel = nullptr);

uint32_t nowSeconds();

}  // namespace burrow
