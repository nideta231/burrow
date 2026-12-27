#include "fs/ops.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>

#include "fs/archive.h"
#include "fs/dir.h"
#include "fs/fmt.h"

namespace burrow::fs {

namespace {

double nowS() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string errText(const std::string& path, int e) { return baseName(path) + ": " + std::strerror(e); }

void waitWhilePaused(Job* j) {
    while (j && j->pause && !j->cancel) usleep(50 * 1000);
}

void setCurrent(Job* j, const std::string& p) {
    if (!j) return;
    std::lock_guard<std::mutex> lk(j->mu);
    j->current = p;
}

void countTree(const std::string& p, uint64_t& bytes, uint64_t& items) {
    std::atomic<bool> no{false};
    TreeSize t = treeSize(p, no);
    bytes += t.bytes;
    items += t.files + t.folders + (isDirectory(p) ? 1 : 0);
}

void copyTimes(const std::string& to, const struct stat& st) {
    struct timespec ts[2] = {st.st_atim, st.st_mtim};
    utimensat(AT_FDCWD, to.c_str(), ts, AT_SYMLINK_NOFOLLOW);
}

}  // namespace

std::string Job::title() const {
    size_t n = sources.size() + restoreItems.size();
    std::string what = n == 1 ? baseName(sources.empty() ? restoreItems[0].originalPath : sources[0])
                              : plural(n, "item", "items");
    switch (kind) {
        case JobKind::Copy: return "Copying " + what + " to " + baseName(dest);
        case JobKind::Move: return "Moving " + what + " to " + baseName(dest);
        case JobKind::Trash: return "Moving " + what + " to Trash";
        case JobKind::Delete: return "Deleting " + what;
        case JobKind::Restore: return "Restoring " + what;
        case JobKind::Extract: return "Extracting " + what;
        case JobKind::Compress: return "Compressing into " + baseName(dest);
    }
    return what;
}

void Job::answerConflict(Resolution r, bool all) {
    {
        std::lock_guard<std::mutex> lk(mu);
        answer = r;
        applyToAll = all;
        if (all) allAnswer = r;
    }
    cv.notify_all();
}

bool copyFile(const std::string& from, const std::string& to, Job* j, std::string& err) {
    struct stat st;
    if (lstat(from.c_str(), &st) != 0) {
        err = errText(from, errno);
        return false;
    }
    if (S_ISLNK(st.st_mode)) {
        char target[4096];
        ssize_t n = readlink(from.c_str(), target, sizeof target - 1);
        if (n < 0 || symlink(std::string(target, size_t(n)).c_str(), to.c_str()) != 0) {
            err = errText(from, errno);
            return false;
        }
        return true;
    }
    int in = open(from.c_str(), O_RDONLY | O_CLOEXEC);
    if (in < 0) {
        err = errText(from, errno);
        return false;
    }
    int out = open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, st.st_mode & 07777);
    if (out < 0) {
        err = errText(to, errno);
        close(in);
        return false;
    }
    // copy_file_range lets btrfs/xfs share blocks (instant) and avoids user-space copies elsewhere.
    off_t left = st.st_size;
    bool ok = true, fallback = false;
    std::vector<char> buf;
    while (left > 0) {
        if (j && j->cancel) {
            ok = false;
            err = "Cancelled";
            break;
        }
        waitWhilePaused(j);
        size_t chunk = size_t(std::min<off_t>(left, 8 << 20));
        ssize_t n = -1;
        if (!fallback) {
            n = copy_file_range(in, nullptr, out, nullptr, chunk, 0);
            if (n < 0 && (errno == EXDEV || errno == ENOSYS || errno == EINVAL || errno == EOPNOTSUPP)) {
                fallback = true;
                buf.resize(1 << 20);
            }
        }
        if (fallback) {
            ssize_t r = read(in, buf.data(), std::min(chunk, buf.size()));
            if (r <= 0) {
                n = r;
            } else {
                ssize_t w = 0;
                while (w < r) {
                    ssize_t k = write(out, buf.data() + w, size_t(r - w));
                    if (k <= 0) break;
                    w += k;
                }
                n = w == r ? r : -1;
            }
        }
        if (n <= 0) {
            if (n < 0) err = errText(to, errno);
            ok = n == 0 && left == 0;
            if (!ok && err.empty()) err = errText(from, EIO);
            break;
        }
        left -= n;
        if (j) j->bytesDone += uint64_t(n);
    }
    close(in);
    if (close(out) != 0 && ok) {
        ok = false;
        err = errText(to, errno);
    }
    if (!ok) {
        unlink(to.c_str());
        return false;
    }
    copyTimes(to, st);
    return true;
}

bool copyTree(const std::string& from, const std::string& to, Job* j, std::string& err) {
    struct stat st;
    if (lstat(from.c_str(), &st) != 0) {
        err = errText(from, errno);
        return false;
    }
    setCurrent(j, from);
    if (!S_ISDIR(st.st_mode)) {
        bool ok = copyFile(from, to, j, err);
        if (j) j->itemsDone++;
        return ok;
    }
    if (isUnderPath(to, from)) {
        err = "Cannot copy a folder into itself";
        return false;
    }
    if (mkdir(to.c_str(), (st.st_mode & 07777) | 0700) != 0 && errno != EEXIST) {
        err = errText(to, errno);
        return false;
    }
    if (j) j->itemsDone++;
    DIR* d = opendir(from.c_str());
    if (!d) {
        err = errText(from, errno);
        return false;
    }
    std::vector<std::string> names;
    while (dirent* de = readdir(d))
        if (std::strcmp(de->d_name, ".") && std::strcmp(de->d_name, "..")) names.push_back(de->d_name);
    closedir(d);
    for (auto& n : names) {
        if (j && j->cancel) {
            err = "Cancelled";
            return false;
        }
        std::string e;
        if (!copyTree(joinPath(from, n), joinPath(to, n), j, e)) {
            if (e == "Cancelled") {
                err = e;
                return false;
            }
            if (j) {
                std::lock_guard<std::mutex> lk(j->mu);
                j->failures.push_back(e);
            } else {
                err = e;
                return false;
            }
        }
    }
    chmod(to.c_str(), st.st_mode & 07777);
    copyTimes(to, st);
    return true;
}

bool moveTree(const std::string& from, const std::string& to, Job* j, std::string& err) {
    if (isUnderPath(to, from)) {
        err = "Cannot move a folder into itself";
        return false;
    }
    setCurrent(j, from);
    if (rename(from.c_str(), to.c_str()) == 0) {
        if (j) {
            uint64_t b = 0, i = 0;
            countTree(to, b, i);
            j->bytesDone += b;
            j->itemsDone += i;
        }
        return true;
    }
    if (errno != EXDEV) {
        err = errText(from, errno);
        return false;
    }
    // Another drive: copy, then remove the original only if everything arrived.
    size_t failuresBefore = 0;
    if (j) {
        std::lock_guard<std::mutex> lk(j->mu);
        failuresBefore = j->failures.size();
    }
    if (!copyTree(from, to, j, err)) return false;
    if (j) {
        std::lock_guard<std::mutex> lk(j->mu);
        if (j->failures.size() != failuresBefore) {
            err = "Some files could not be copied; the originals were kept";
            return false;
        }
    }
    return removeTree(from, err);
}

size_t undoTransfer(JobKind kind, const std::vector<std::pair<std::string, std::string>>& pairs,
                    const std::vector<TrashItem>& replaced, std::string& err) {
    size_t done = 0;
    for (auto it = pairs.rbegin(); it != pairs.rend(); ++it) {
        auto& [from, to] = *it;
        if (to.empty()) continue;
        if (kind == JobKind::Copy) {
            // Undoing a copy never destroys data for good: the copies go to the Trash.
            TrashItem ti;
            if (trashPath(to, ti, err)) ++done;
        } else if (exists(from)) {
            err = "\"" + baseName(from) + "\" already exists in " + parentPath(from);
        } else {
            std::error_code ec;
            std::filesystem::create_directories(parentPath(from), ec);  // a merge removes the source folders it emptied
            if (moveTree(to, from, nullptr, err)) ++done;
        }
    }
    for (auto& t : replaced) {
        std::string to;
        restoreItem(t, to, err);
    }
    return done;
}

bool makeFolder(const std::string& path, std::string& err) {
    if (mkdir(path.c_str(), 0755) != 0) {
        err = errno == EEXIST ? "Something with that name already exists" : errText(path, errno);
        return false;
    }
    return true;
}

bool makeEmptyFile(const std::string& path, std::string& err) {
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) {
        err = errno == EEXIST ? "Something with that name already exists" : errText(path, errno);
        return false;
    }
    close(fd);
    return true;
}

bool renamePath(const std::string& from, const std::string& to, std::string& err) {
    if (from == to) return true;
    std::string name = baseName(to);
    if (name.empty() || name == "." || name == ".." || name.find('/') != std::string::npos) {
        err = "A name can't be empty or contain \"/\"";
        return false;
    }
    // Same name except letter case (Report -> report) is fine on case-insensitive drives too.
    bool caseOnly = false;
    if (from.size() == to.size()) {
        caseOnly = true;
        for (size_t i = 0; i < from.size(); ++i)
            if (std::tolower((unsigned char)from[i]) != std::tolower((unsigned char)to[i])) caseOnly = false;
    }
    if (!caseOnly && exists(to)) {
        err = "\"" + name + "\" already exists here";
        return false;
    }
    if (rename(from.c_str(), to.c_str()) != 0) {
        err = errText(from, errno);
        return false;
    }
    return true;
}

bool setMode(const std::string& path, uint32_t mode, std::string& err) {
    if (chmod(path.c_str(), mode & 07777) != 0) {
        err = errText(path, errno);
        return false;
    }
    return true;
}

// ---------------- runner ----------------

namespace {

Resolution askConflict(Job& j, const std::string& src, const std::string& dst) {
    std::unique_lock<std::mutex> lk(j.mu);
    if (j.applyToAll && j.allAnswer != Resolution::None) return j.allAnswer;
    FileEntry a, b;
    statEntry(src, a);
    statEntry(dst, b);
    j.conflict = {src, dst, b.dir, a.dir, a.size, b.size, a.mtime, b.mtime};
    j.answer = Resolution::None;
    j.state = JobState::AskConflict;
    lk.unlock();
    j.cv.notify_all();
    lk.lock();
    j.cv.wait(lk, [&] { return j.answer != Resolution::None || j.cancel; });
    j.state = JobState::Running;
    return j.cancel ? Resolution::Cancel : j.answer;
}

using Fail = std::function<void(const std::string&)>;

// Copies or moves one item to a path that is free, or was freed by moving `old` to the Trash.
bool transferItem(Job& j, const std::string& from, const std::string& to, const TrashItem* old, const Fail& fail) {
    std::string e;
    bool ok = j.kind == JobKind::Copy ? copyTree(from, to, &j, e) : moveTree(from, to, &j, e);
    if (!ok && e != "Cancelled") fail(e);
    // Nothing arrived: put the replaced item back.
    std::string restored;
    if (!ok && old && !exists(to) && restoreItem(*old, restored, e)) old = nullptr;
    std::lock_guard<std::mutex> lk(j.mu);
    if (ok) j.undo.emplace_back(from, to);
    if (old) j.trashed.push_back(*old);
    return ok;
}

// Copies or moves the contents of a folder into an existing one. Files that are replaced go to the Trash first.
void mergeTree(Job& j, const std::string& from, const std::string& to, const Fail& fail) {
    setCurrent(&j, from);
    std::error_code ec;
    std::string realFrom = std::filesystem::canonical(from, ec).string();
    std::string realTo = std::filesystem::canonical(to, ec).string();
    if (ec || realFrom == realTo || isUnderPath(realTo, realFrom)) {
        fail(ec ? baseName(from) + ": " + ec.message() : "Cannot merge a folder into itself");
        return;
    }
    DIR* d = opendir(from.c_str());
    if (!d) {
        fail(errText(from, errno));
        return;
    }
    std::vector<std::string> names;
    while (dirent* de = readdir(d))
        if (std::strcmp(de->d_name, ".") && std::strcmp(de->d_name, "..")) names.push_back(de->d_name);
    closedir(d);
    j.itemsDone++;
    for (auto& n : names) {
        if (j.cancel) return;
        waitWhilePaused(&j);
        std::string src = joinPath(from, n), dst = joinPath(to, n);
        struct stat ss, ds;
        if (lstat(src.c_str(), &ss) != 0) {
            fail(errText(src, errno));
            continue;
        }
        if (lstat(dst.c_str(), &ds) != 0) {
            transferItem(j, src, dst, nullptr, fail);
        } else if (S_ISDIR(ss.st_mode) && isDirectory(dst)) {
            mergeTree(j, src, dst, fail);
        } else if (S_ISDIR(ss.st_mode) || S_ISDIR(ds.st_mode)) {
            fail("\"" + n + "\" is a file in one folder and a folder in the other; both were kept");
        } else {
            // No Trash on this drive: keep the old file rather than lose it.
            TrashItem old;
            std::string e;
            if (trashPath(dst, old, e)) transferItem(j, src, dst, &old, fail);
            else fail(e);
        }
    }
    if (j.kind == JobKind::Move) rmdir(from.c_str());  // stays if something in it could not be moved
}

void runJob(Job& j, JobRunner& r) {
    j.startedAt = nowS();
    uint64_t bytes = 0, items = 0;
    if (j.kind == JobKind::Copy || j.kind == JobKind::Move || j.kind == JobKind::Compress)
        for (auto& s : j.sources) countTree(s, bytes, items);
    else items = j.sources.size() + j.restoreItems.size();
    j.bytesTotal = bytes;
    j.itemsTotal = items;
    auto touch = [&](const std::string& p) {
        if (r.onTouched) r.onTouched(p);
    };
    auto fail = [&](const std::string& e) {
        std::lock_guard<std::mutex> lk(j.mu);
        if (j.error.empty()) j.error = e;
        j.failures.push_back(e);
    };

    if (j.kind == JobKind::Copy || j.kind == JobKind::Move) {
        for (auto& src : j.sources) {
            if (j.cancel) break;
            std::string name = baseName(src);
            std::string dst = joinPath(j.dest, name);
            TrashItem old;
            bool replaced = false;
            bool samePlace = parentPath(src) == j.dest;
            if (j.kind == JobKind::Move && samePlace) continue;  // moving onto itself: nothing to do
            if (samePlace) {
                dst = joinPath(j.dest, uniqueName(j.dest, name));  // Ctrl+C, Ctrl+V in the same folder
            } else if (exists(dst)) {
                Resolution res = askConflict(j, src, dst);
                if (res == Resolution::Cancel) {
                    j.cancel = true;
                    break;
                }
                if (res == Resolution::Skip) continue;
                if (res == Resolution::KeepBoth) dst = joinPath(j.dest, uniqueName(j.dest, name));
                if (res == Resolution::Replace) {
                    // Replacing a folder merges into it; replacing a file goes to the Trash first (undoable).
                    struct stat st;
                    if (isDirectory(dst) && lstat(src.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                        mergeTree(j, src, dst, fail);
                        if (!j.cancel) {
                            std::lock_guard<std::mutex> lk(j.mu);
                            j.done.emplace_back(src, dst);
                        }
                        touch(dst);
                        if (j.kind == JobKind::Move) touch(parentPath(src));
                        continue;
                    }
                    if (!isDirectory(dst) || !isDirectory(src)) {
                        std::string e;
                        replaced = trashPath(dst, old, e);
                        if (!replaced && !removeTree(dst, e)) {
                            fail(e);
                            continue;
                        }
                    }
                }
            }
            if (transferItem(j, src, dst, replaced ? &old : nullptr, fail)) {
                std::lock_guard<std::mutex> lk(j.mu);
                j.done.emplace_back(src, dst);
            }
            if (j.kind == JobKind::Move) touch(parentPath(src));
        }
        touch(j.dest);
    } else if (j.kind == JobKind::Trash || j.kind == JobKind::Delete) {
        for (auto& src : j.sources) {
            if (j.cancel) break;
            setCurrent(&j, src);
            std::string e;
            if (j.kind == JobKind::Trash) {
                TrashItem ti;
                if (trashPath(src, ti, e)) {
                    std::lock_guard<std::mutex> lk(j.mu);
                    j.trashed.push_back(ti);
                    j.done.emplace_back(src, ti.trashedPath);
                } else {
                    fail(e);
                }
            } else if (!removeTree(src, e)) {
                fail(e);
            } else {
                std::lock_guard<std::mutex> lk(j.mu);
                j.done.emplace_back(src, "");
            }
            j.itemsDone++;
            touch(parentPath(src));
        }
    } else if (j.kind == JobKind::Restore) {
        for (auto& it : j.restoreItems) {
            if (j.cancel) break;
            setCurrent(&j, it.originalPath);
            std::string to, e;
            if (restoreItem(it, to, e)) {
                std::lock_guard<std::mutex> lk(j.mu);
                j.done.emplace_back(it.trashedPath, to);
            } else {
                fail(e);
            }
            j.itemsDone++;
            touch(parentPath(it.originalPath));
        }
    } else if (j.kind == JobKind::Extract) {
        for (auto& src : j.sources) {
            if (j.cancel) break;
            setCurrent(&j, src);
            std::string out, e;
            if (extractArchive(src, j.dest, out, &j.cancel, e)) {
                std::lock_guard<std::mutex> lk(j.mu);
                j.done.emplace_back(src, out);
            } else if (!j.cancel) {
                fail(e);
            }
            j.itemsDone++;
        }
        touch(j.dest);
    } else if (j.kind == JobKind::Compress) {
        setCurrent(&j, j.dest);
        std::string e;
        if (compressPaths(j.sources, j.dest, &j.cancel, e)) {
            std::lock_guard<std::mutex> lk(j.mu);
            j.done.emplace_back("", j.dest);
            j.bytesDone = j.bytesTotal.load();
        } else if (!j.cancel) {
            fail(e);
        }
        touch(parentPath(j.dest));
    }
    j.finishedAt = nowS();
    j.state = j.cancel ? JobState::Cancelled : (j.error.empty() ? JobState::Done : JobState::Failed);
}

}  // namespace

JobRunner::~JobRunner() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& j : jobs_) {
            j->cancel = true;
            j->cv.notify_all();
        }
    }
    for (auto& t : threads_)
        if (t.joinable()) t.join();
}

std::shared_ptr<Job> JobRunner::start(JobKind kind, std::vector<std::string> sources, std::string dest) {
    auto j = std::make_shared<Job>();
    j->kind = kind;
    j->sources = std::move(sources);
    j->dest = std::move(dest);
    {
        std::lock_guard<std::mutex> lk(mu_);
        j->id = nextId_++;
        jobs_.push_back(j);
    }
    threads_.emplace_back([this, j] {
        runJob(*j, *this);
        if (onChange) onChange();
    });
    if (onChange) onChange();
    return j;
}

std::shared_ptr<Job> JobRunner::startRestore(std::vector<TrashItem> items) {
    auto j = std::make_shared<Job>();
    j->kind = JobKind::Restore;
    j->restoreItems = std::move(items);
    {
        std::lock_guard<std::mutex> lk(mu_);
        j->id = nextId_++;
        jobs_.push_back(j);
    }
    threads_.emplace_back([this, j] {
        runJob(*j, *this);
        if (onChange) onChange();
    });
    return j;
}

std::vector<std::shared_ptr<Job>> JobRunner::jobs() {
    std::lock_guard<std::mutex> lk(mu_);
    return jobs_;
}

void JobRunner::forget(int id) {
    std::lock_guard<std::mutex> lk(mu_);
    for (size_t i = 0; i < jobs_.size(); ++i)
        if (jobs_[i]->id == id) {
            jobs_.erase(jobs_.begin() + long(i));
            return;
        }
}

bool JobRunner::anyActive() {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& j : jobs_) {
        JobState s = j->state;
        if (s == JobState::Running || s == JobState::Paused || s == JobState::AskConflict) return true;
    }
    return false;
}

}  // namespace burrow::fs
