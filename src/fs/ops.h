// Long file operations (copy, move, trash, delete, extract, compress) as background jobs with
// progress, pause/cancel, a conflict prompt the UI answers, and a record for Undo.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "fs/trash.h"

namespace burrow::fs {

enum class JobKind { Copy, Move, Trash, Delete, Restore, Extract, Compress };
enum class JobState { Running, Paused, AskConflict, Done, Failed, Cancelled };
enum class Resolution { None, Skip, Replace, KeepBoth, Cancel };

struct Conflict {
    std::string source, target;
    bool targetIsDir = false, sourceIsDir = false;
    uint64_t sourceSize = 0, targetSize = 0;
    int64_t sourceTime = 0, targetTime = 0;
};

struct Job {
    int id = 0;
    JobKind kind = JobKind::Copy;
    std::vector<std::string> sources;
    std::string dest;                 // target folder (copy/move/extract) or archive file (compress)
    std::vector<TrashItem> restoreItems;

    std::atomic<JobState> state{JobState::Running};
    std::atomic<bool> cancel{false};
    std::atomic<bool> pause{false};
    std::atomic<uint64_t> bytesDone{0}, bytesTotal{0}, itemsDone{0}, itemsTotal{0};
    double startedAt = 0, finishedAt = 0;  // seconds (steady clock)

    mutable std::mutex mu;
    std::condition_variable cv;
    std::string current;        // file being processed
    std::string error;          // first failure, shown to the user
    std::vector<std::string> failures;
    Conflict conflict;          // valid while state == AskConflict
    Resolution answer = Resolution::None;
    bool applyToAll = false;
    Resolution allAnswer = Resolution::None;

    // What happened, for messages and for selecting the results: pairs of (from, to).
    std::vector<std::pair<std::string, std::string>> done;
    // Copy and move: what Undo takes back. Same as `done`, except that a merged folder is listed as the items
    // that arrived in it, so Undo leaves alone what was there before.
    std::vector<std::pair<std::string, std::string>> undo;
    std::vector<TrashItem> trashed;  // trashed by the job, or replaced by what it copied or moved

    std::string title() const;
    std::string currentFile() const {
        std::lock_guard<std::mutex> lk(mu);
        return current;
    }
    void answerConflict(Resolution r, bool all);
};

class JobRunner {
public:
    ~JobRunner();
    std::shared_ptr<Job> start(JobKind kind, std::vector<std::string> sources, std::string dest);
    std::shared_ptr<Job> startRestore(std::vector<TrashItem> items);
    std::vector<std::shared_ptr<Job>> jobs();
    void forget(int id);          // drop a finished job from the list
    bool anyActive();
    std::function<void()> onChange;  // called from worker threads (wake the UI)
    std::function<void(const std::string&)> onTouched;  // a folder changed (tell the index)

private:
    std::mutex mu_;
    std::vector<std::shared_ptr<Job>> jobs_;
    std::vector<std::thread> threads_;
    int nextId_ = 1;
};

// Synchronous helpers (also used by the jobs and the tests).
bool copyFile(const std::string& from, const std::string& to, Job* progress, std::string& err);
bool copyTree(const std::string& from, const std::string& to, Job* progress, std::string& err);
bool moveTree(const std::string& from, const std::string& to, Job* progress, std::string& err);
// Takes back a copy or move: copies go to the Trash, moved items go back, then replaced items are restored.
// Returns how many items were taken back; err holds the last failure.
size_t undoTransfer(JobKind kind, const std::vector<std::pair<std::string, std::string>>& pairs,
                    const std::vector<TrashItem>& replaced, std::string& err);
bool makeFolder(const std::string& path, std::string& err);
bool makeEmptyFile(const std::string& path, std::string& err);
bool renamePath(const std::string& from, const std::string& to, std::string& err);  // refuses to overwrite
bool setMode(const std::string& path, uint32_t mode, std::string& err);

}  // namespace burrow::fs
