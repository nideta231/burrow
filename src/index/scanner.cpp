#include "index/scanner.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace burrow {

uint32_t nowSeconds() { return uint32_t(std::time(nullptr)); }

namespace {

bool realFs(const std::string& type) {
    static const char* kReal[] = {"ext2", "ext3",  "ext4",   "btrfs",    "xfs",     "f2fs",  "zfs",
                                  "ntfs", "ntfs3", "fuseblk", "vfat",    "exfat",   "jfs",   "reiserfs",
                                  "bcachefs", "nilfs2", "hfsplus", "apfs", "msdos", "udf"};
    for (const char* t : kReal)
        if (type == t) return true;
    return false;
}

std::string unescapeMount(const char* s) {
    // /proc/self/mounts writes spaces as \040 etc.
    std::string out;
    for (const char* p = s; *p; ++p) {
        if (p[0] == '\\' && p[1] >= '0' && p[1] <= '7' && p[2] && p[3]) {
            out.push_back(char((p[1] - '0') * 64 + (p[2] - '0') * 8 + (p[3] - '0')));
            p += 3;
        } else {
            out.push_back(*p);
        }
    }
    return out;
}

struct Item {
    std::string name;
    uint64_t size;
    uint32_t mtime;
    uint8_t flags;
    bool recurse;
};

// "node_modules" matches the folder name anywhere; "drive_c/windows" matches the path's end.
bool excludedName(const std::string& name, const std::string& path, const std::vector<std::string>& names) {
    for (const std::string& n : names) {
        if (n.find('/') == std::string::npos) {
            if (n == name) return true;
        } else if (path.size() > n.size() && path.compare(path.size() - n.size(), n.size(), n) == 0 &&
                   path[path.size() - n.size() - 1] == '/') {
            return true;
        }
    }
    return false;
}

// Reads one folder from disk. Returns false when it cannot be opened.
bool listDisk(const std::string& path, bool parentHidden, dev_t dev, const ScanOptions& opt,
              const std::vector<std::string>& rootPaths, std::vector<Item>& out) {
    out.clear();
    int fd = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOATIME);
    if (fd < 0) fd = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return false;
    DIR* d = fdopendir(fd);
    if (!d) {
        close(fd);
        return false;
    }
    std::string child;
    while (dirent* e = readdir(d)) {
        const char* n = e->d_name;
        if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0))) continue;
        struct stat st;
        if (fstatat(fd, n, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        Item it;
        it.name = n;
        it.flags = 0;
        it.recurse = false;
        if (parentHidden || n[0] == '.') it.flags |= kFlagHidden;
        if (S_ISLNK(st.st_mode)) it.flags |= kFlagLink;
        bool dir = S_ISDIR(st.st_mode);
        if (dir) it.flags |= kFlagDir;
        it.size = dir ? 0 : uint64_t(st.st_size);
        it.mtime = uint32_t(st.st_mtime);
        if (dir) {
            child = path;
            if (child.back() != '/') child.push_back('/');
            child += n;
            if (isExcluded(child, opt.excludes)) continue;
            // Another indexed root (a separate mount): it appears once, as that root.
            if (std::find(rootPaths.begin(), rootPaths.end(), child) != rootPaths.end()) continue;
            if (excludedName(it.name, child, opt.excludeNames)) {
                it.flags |= kFlagSkip;  // listed, but its contents are generated: not indexed
            } else {
                it.recurse = st.st_dev == dev;
            }
        }
        out.push_back(std::move(it));
    }
    closedir(d);
    return true;
}

struct Job {
    std::string path;
    uint32_t id;
    bool hidden;
};

// Parallel breadth-first walk below already-indexed folders `start`.
void walk(Index& ix, std::shared_mutex& mu, const ScanOptions& opt, ScanProgress* prog, std::vector<Job> start,
          dev_t dev, const std::vector<std::string>& rootPaths) {
    std::mutex qm;
    std::condition_variable cv;
    std::deque<Job> queue(start.begin(), start.end());
    int busy = 0;
    int threads = opt.threads > 0 ? opt.threads : int(std::min(8u, std::max(1u, std::thread::hardware_concurrency())));
    auto worker = [&]() {
        std::vector<Item> items;
        std::vector<Job> found;
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> lk(qm);
                cv.wait(lk, [&] { return !queue.empty() || busy == 0 || (prog && prog->cancel); });
                if (queue.empty() || (prog && prog->cancel)) {
                    cv.notify_all();
                    return;
                }
                job = std::move(queue.front());
                queue.pop_front();
                ++busy;
            }
            found.clear();
            if (listDisk(job.path, job.hidden, dev, opt, rootPaths, items)) {
                std::unique_lock<std::shared_mutex> wl(mu);
                for (Item& it : items) {
                    uint32_t id = ix.add(it.name, job.id, it.size, it.mtime, it.flags);
                    if (it.recurse) {
                        std::string p = job.path;
                        if (p.back() != '/') p.push_back('/');
                        p += it.name;
                        found.push_back({std::move(p), id, (it.flags & kFlagHidden) != 0});
                    }
                }
            }
            if (prog) {
                prog->entries += items.size();
                prog->dirs += 1;
            }
            {
                std::lock_guard<std::mutex> lk(qm);
                for (Job& j : found) queue.push_back(std::move(j));
                --busy;
            }
            cv.notify_all();
        }
    };
    std::vector<std::thread> pool;
    for (int i = 0; i < threads; ++i) pool.emplace_back(worker);
    for (auto& t : pool) t.join();
}

}  // namespace

std::vector<std::string> defaultExcludeNames() {
    return {"node_modules", ".git", ".hg", ".svn", "__pycache__", ".venv", ".tox", ".mypy_cache", ".pytest_cache",
            ".gradle", ".dart_tool", ".next", ".nuxt", ".turbo", ".parcel-cache", ".angular", ".svelte-kit",
            ".terraform", ".cxx", ".expo", "bower_components", ".ccls-cache", ".cache", "cache", ".uv-cache",
            "site-packages", "dist-packages",
            // Chromium/Electron app data (Slack, Notion, VS Code, Discord...)
            "Cache", "Code Cache", "GPUCache", "CacheStorage", "Service Worker", "blob_storage", "IndexedDB",
            "Session Storage", "DawnCache", "DawnGraphiteCache", "DawnWebGPUCache", "GrShaderCache",
            "ShaderCache", "Crashpad", "component_crx_cache", "Partitions",
            // Windows system files inside Wine/Proton prefixes
            "drive_c/windows"};
}

std::vector<std::string> defaultHomeExcludes(const std::string& h) {
    return {h + "/.cache", h + "/.npm", h + "/.yarn", h + "/.pnpm-store", h + "/.cargo/registry", h + "/.cargo/git",
            h + "/.rustup", h + "/.gradle", h + "/.m2", h + "/.pub-cache", h + "/.nuget", h + "/go/pkg",
            h + "/.local/share/Trash", h + "/.local/share/pnpm", h + "/.local/share/fnm", h + "/.local/share/uv",
            h + "/.local/share/Steam", h + "/.local/share/umu", h + "/.local/share/flatpak", h + "/.var/app",
            h + "/.local/share/containers", h + "/.local/share/baloo", h + "/.mozilla", h + "/.wine",
            h + "/.config/BraveSoftware", h + "/.config/google-chrome", h + "/.config/chromium",
            h + "/snap"};
}

namespace {
bool systemMount(const std::string& d) {
    static const char* data[] = {"/mnt", "/media", "/run/media", "/data", "/srv/data"};
    for (const char* p : data)
        if (d == p || d.rfind(std::string(p) + "/", 0) == 0) return false;
    return d == "/" || d == "/srv" || d == "/root" || d == "/opt" || d == "/usr" || d.rfind("/var", 0) == 0 ||
           d.rfind("/usr/", 0) == 0 || d.rfind("/opt/", 0) == 0 || d == "/home";
}
}  // namespace

std::vector<std::string> defaultRoots(bool includeSystem) {
    std::vector<std::string> roots;
    std::string home;
    if (const char* h = std::getenv("HOME")) home = h;
    if (!includeSystem && !home.empty()) roots.push_back(home);
    FILE* f = std::fopen("/proc/self/mounts", "r");
    if (!f) return roots.empty() ? std::vector<std::string>{"/"} : roots;
    char dev[512], dir[4096], type[128];
    while (std::fscanf(f, "%511s %4095s %127s %*[^\n]", dev, dir, type) == 3) {
        std::string d = unescapeMount(dir);
        if (!realFs(type)) continue;
        if (d.rfind("/proc", 0) == 0 || d.rfind("/sys", 0) == 0 || d.rfind("/dev", 0) == 0 || d == "/boot" ||
            d.rfind("/boot/", 0) == 0 || d == "/efi" || d.rfind("/var/lib/docker", 0) == 0 ||
            d.rfind("/var/lib/containers", 0) == 0 || d.rfind("/snap", 0) == 0 || d == "/swap" ||
            d.rfind("/.snapshots", 0) == 0 || d == "/var/cache" || d == "/var/log" || d == "/var/tmp" ||
            d == "/tmp" || (d.rfind("/run", 0) == 0 && d.rfind("/run/media", 0) != 0))
            continue;
        if (!includeSystem) {
            if (systemMount(d)) continue;
            // Under home it is a second drive (~/SecondaryStorage); under another user's home, skip.
            if (d.rfind("/home/", 0) == 0 && !home.empty() && d.rfind(home + "/", 0) != 0) continue;
        }
        if (std::find(roots.begin(), roots.end(), d) == roots.end()) roots.push_back(d);
    }
    std::fclose(f);
    if (roots.empty()) roots.push_back("/");
    std::sort(roots.begin(), roots.end());
    return roots;
}

std::vector<std::string> defaultExcludes() {
    return {"/proc", "/sys", "/dev", "/run/user", "/tmp", "/var/tmp", "/var/cache", "/var/log", "/var/lib/docker",
            "/var/lib/containers", "/.snapshots", "/lost+found"};
}

bool isExcluded(const std::string& path, const std::vector<std::string>& excludes) {
    for (const std::string& e : excludes) {
        if (path.size() >= e.size() && path.compare(0, e.size(), e) == 0 &&
            (path.size() == e.size() || path[e.size()] == '/'))
            return true;
    }
    return false;
}

void scanAll(Index& ix, std::shared_mutex& mu, const ScanOptions& opt, ScanProgress& prog) {
    prog.running = true;
    std::vector<std::string> roots = opt.roots.empty() ? defaultRoots() : opt.roots;
    for (const std::string& r : roots) {
        if (prog.cancel) break;
        struct stat st;
        if (lstat(r.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        uint32_t id;
        {
            std::unique_lock<std::shared_mutex> wl(mu);
            id = ix.add(r, kNone, 0, uint32_t(st.st_mtime), kFlagDir | kFlagRoot);
        }
        walk(ix, mu, opt, &prog, {{r, id, false}}, st.st_dev, roots);
    }
    {
        std::unique_lock<std::shared_mutex> wl(mu);
        ix.shrink();
    }
    prog.running = false;
}

namespace {
uint32_t rootOf(const Index& ix, uint32_t id) {
    while (ix.parent[id] != kNone) id = ix.parent[id];
    return id;
}
}  // namespace

namespace {
// One folder against the disk. `kids` are its live children; removed folders are marked dead
// at once and queued in `toKill`, whose subtrees the caller removes in one pass (killTrees).
RescanStats rescanOne(Index& ix, uint32_t dir, const std::string& path, const ScanOptions& opt,
                      const std::vector<uint32_t>& kids, const std::vector<std::string>& rootPaths,
                      std::vector<uint32_t>& toKill) {
    RescanStats st;
    if (ix.flags[dir] & kFlagSkip) return st;
    struct stat ds;
    if (lstat(path.c_str(), &ds) != 0 || !S_ISDIR(ds.st_mode)) {
        if (!(ix.flags[dir] & kFlagRoot)) {
            ix.kill(dir);
            toKill.push_back(dir);
            st.removed++;
        }
        return st;
    }
    ix.mtime[dir] = uint32_t(ds.st_mtime);
    std::vector<Item> items;
    bool hidden = ix.flags[dir] & kFlagHidden;
    struct stat rs;
    std::string rootPath(ix.name(rootOf(ix, dir)));
    dev_t dev = lstat(rootPath.c_str(), &rs) == 0 ? rs.st_dev : ds.st_dev;
    if (!listDisk(path, hidden, dev, opt, rootPaths, items)) return st;

    // Owned keys: ix.add() below can move the name arena, which would leave views dangling.
    std::unordered_map<std::string, uint32_t> have;
    for (uint32_t c : kids)
        if (!ix.isDead(c)) have.emplace(ix.name(c), c);
    std::vector<Job> newDirs;
    for (Item& it : items) {
        auto h = have.find(it.name);
        if (h != have.end()) {
            uint32_t c = h->second;
            bool sameType = (ix.flags[c] & (kFlagDir | kFlagLink)) == (it.flags & (kFlagDir | kFlagLink));
            if (sameType) {
                if (ix.sizeOf(c) != it.size || (!(it.flags & kFlagDir) && ix.mtime[c] != it.mtime)) {
                    ix.setSize(c, it.size);
                    ix.mtime[c] = it.mtime;
                    st.updated++;
                }
                have.erase(h);
                continue;
            }
            ix.kill(c);
            toKill.push_back(c);
            st.removed++;
            have.erase(h);
        }
        uint32_t id = ix.add(it.name, dir, it.size, it.mtime, it.flags);
        st.added++;
        if (it.recurse) {
            std::string p = path;
            if (p.back() != '/') p.push_back('/');
            p += it.name;
            newDirs.push_back({std::move(p), id, (it.flags & kFlagHidden) != 0});
        }
    }
    for (auto& [name, c] : have) {
        ix.kill(c);
        toKill.push_back(c);
        st.removed++;
    }
    if (!newDirs.empty()) {
        // The caller already holds the lock: walk with a private mutex, single-threaded.
        std::shared_mutex local;
        ScanOptions one = opt;
        one.threads = 1;
        size_t before = ix.count();
        walk(ix, local, one, nullptr, std::move(newDirs), dev, rootPaths);
        st.added += ix.count() - before;
    }
    return st;
}

std::vector<std::string> rootPaths(const Index& ix) {
    std::vector<std::string> out;
    for (uint32_t r : ix.roots()) out.emplace_back(ix.name(r));
    return out;
}

bool underDead(const Index& ix, uint32_t id) {
    for (uint32_t c = id; c != kNone; c = ix.parent[c])
        if (ix.isDead(c)) return true;
    return false;
}
}  // namespace

RescanStats rescanDir(Index& ix, uint32_t dir, const std::string& path, const ScanOptions& opt) {
    std::vector<uint32_t> toKill;
    RescanStats st = rescanOne(ix, dir, path, opt, ix.children(dir), rootPaths(ix), toKill);
    ix.killTrees(toKill);
    return st;
}

RescanStats sweep(Index& ix, std::shared_mutex& mu, const ScanOptions& opt, bool deep,
                  const std::atomic<bool>* cancel) {
    RescanStats total;
    std::vector<std::pair<uint32_t, std::string>> changed;
    std::vector<uint32_t> fileUpdates;
    std::vector<std::pair<uint64_t, uint32_t>> fileValues;
    {
        std::shared_lock<std::shared_mutex> rl(mu);
        std::string p;
        size_t n = ix.count();
        for (uint32_t i = 0; i < n; ++i) {
            if (cancel && *cancel) return total;
            uint8_t fl = ix.flags[i];
            if (fl & kFlagDead) continue;
            bool dir = fl & kFlagDir;
            if (!dir && !deep) continue;
            if (fl & (kFlagLink | kFlagSkip)) continue;
            p.clear();
            ix.appendPath(i, p);
            struct stat st;
            if (lstat(p.c_str(), &st) != 0) {
                if (ix.parent[i] != kNone) changed.emplace_back(ix.parent[i], std::string());
                continue;
            }
            if (dir) {
                if (uint32_t(st.st_mtime) != ix.mtime[i]) changed.emplace_back(i, p);
            } else if (uint64_t(st.st_size) != ix.sizeOf(i) || uint32_t(st.st_mtime) != ix.mtime[i]) {
                fileUpdates.push_back(i);
                fileValues.emplace_back(uint64_t(st.st_size), uint32_t(st.st_mtime));
            }
        }
    }
    std::unique_lock<std::shared_mutex> wl(mu);
    for (size_t k = 0; k < fileUpdates.size(); ++k) {
        uint32_t i = fileUpdates[k];
        if (ix.isDead(i)) continue;
        ix.setSize(i, fileValues[k].first);
        ix.mtime[i] = fileValues[k].second;
        total.updated++;
    }
    std::sort(changed.begin(), changed.end());
    changed.erase(std::unique(changed.begin(), changed.end(),
                              [](auto& a, auto& b) { return a.first == b.first; }),
                  changed.end());
    if (changed.empty()) return total;
    // The children of every changed folder in one pass over the index, and every removed
    // subtree in one more: per-folder passes made a big checkout or unpack cost folders x entries.
    std::vector<uint8_t> wanted(ix.count(), 0);
    for (auto& [id, path] : changed) wanted[id] = 1;
    std::unordered_map<uint32_t, std::vector<uint32_t>> kids;
    kids.reserve(changed.size());
    for (uint32_t i = 0; i < ix.count(); ++i)
        if (ix.parent[i] != kNone && wanted[ix.parent[i]] && !ix.isDead(i)) kids[ix.parent[i]].push_back(i);
    static const std::vector<uint32_t> kNoKids;
    std::vector<uint32_t> toKill;
    std::vector<std::string> roots = rootPaths(ix);  // once: roots() is a pass over the index too
    for (auto& [id, path] : changed) {
        if (underDead(ix, id)) continue;  // its folder went away earlier in this sweep
        std::string p = path.empty() ? ix.path(id) : path;
        auto k = kids.find(id);
        RescanStats s = rescanOne(ix, id, p, opt, k == kids.end() ? kNoKids : k->second, roots, toKill);
        total.added += s.added;
        total.removed += s.removed;
        total.updated += s.updated;
    }
    ix.killTrees(toKill);
    return total;
}

}  // namespace burrow
