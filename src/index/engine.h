// The index service: owns the index, keeps it fresh, answers searches.
// Runs inside `burrow daemon` (shared by the window, the CLI and KRunner) and, as a fallback,
// inside the window itself when no daemon can be started.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string>
#include <thread>
#include <vector>

#include "index/index.h"
#include "index/scanner.h"
#include "index/search.h"

namespace burrow {

struct EngineConfig {
    std::vector<std::string> roots;     // empty = every real mounted drive
    std::vector<std::string> excludes;  // added to defaultExcludes()
    std::string snapshotFile;           // empty = ~/.cache/burrow/index.bin
    int sweepSeconds = 60;              // folder-only check for added/removed/renamed entries
    int deepSweepSeconds = 1800;        // also re-checks file sizes and dates
    bool watchHome = true;              // instant updates for folders near home (inotify)
    bool includeSystem = false;         // also index "/" (usr, etc, opt...)
    bool smartExcludes = true;          // skip node_modules, .git, caches, package stores
};

// The scan settings the service uses for a config (also used by `burrow bench`).
ScanOptions scanOptionsFor(const EngineConfig& cfg);

// Reads ~/.config/burrow/index.conf ("root = /path", "exclude = /path", "sweep = 60").
EngineConfig loadEngineConfig();
std::string configDir();
std::string cacheDir();
std::string runtimeDir();
std::string homeDir();

struct Row {
    std::string path;
    uint64_t size = 0;
    uint32_t mtime = 0;
    uint8_t flags = 0;
    int32_t score = 0;
};

struct Page {
    std::vector<Row> rows;
    uint64_t total = 0;
    double ms = 0;
    bool fuzzy = false;
    std::string error;
};

struct EngineStatus {
    uint64_t entries = 0;
    uint64_t files = 0, folders = 0;
    uint64_t memoryBytes = 0;
    bool scanning = false;
    uint64_t scanned = 0;
    uint32_t lastSweep = 0;
    uint32_t snapshotTime = 0;
    std::vector<std::string> roots;
    int watches = 0;
};

class Engine {
public:
    explicit Engine(EngineConfig cfg);
    ~Engine();
    void start();  // loads the snapshot (or scans) and starts the background keeper
    void stop();

    Page search(const std::string& text, SortKey sort, bool desc, size_t offset, size_t limit,
                const std::string& scopeDir);
    // Content search over the name-query matches (or every file under scopeDir). Blocking.
    void content(const std::string& text, const std::string& scopeDir, const std::atomic<bool>& cancel,
                 const std::function<void(ContentHit&&)>& onHit, uint64_t* scanned);
    void touch(const std::string& dir);  // a folder changed: rescan it now
    void rebuild();                      // throw the index away and scan again
    EngineStatus status();
    bool saveSnapshot();

private:
    void keeperLoop();
    void initialLoad();
    void watchSetup();
    void handleInotify();
    void addWatch(const std::string& path, int depth);

    EngineConfig cfg_;
    ScanOptions scan_;
    Index ix_;
    std::shared_mutex mu_;
    ScanProgress prog_;
    std::thread keeper_;
    std::atomic<bool> stop_{false};
    std::mutex wakeMu_;
    std::condition_variable wake_;
    std::set<std::string> dirty_;  // folders to rescan soon (from touch() and inotify)
    std::atomic<bool> rebuild_{false};
    std::atomic<bool> dirtySnapshot_{false};
    uint32_t lastSweep_ = 0, lastDeep_ = 0, snapshotTime_ = 0;
    int inotify_ = -1;
    struct Watch {
        int wd;
        std::string path;
        int depth;  // how many levels below it are watched too
    };
    std::vector<Watch> watches_;
    std::vector<std::pair<std::string, int>> newDirs_;  // folders made or moved in: watch them next
};

}  // namespace burrow
