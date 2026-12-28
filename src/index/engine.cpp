#include "index/engine.h"

#include <algorithm>

#include <malloc.h>
#include <poll.h>
#include <pwd.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>

namespace burrow {

namespace {
int gWakeFd = -1;

void mkdirs(const std::string& p) {
    std::string cur;
    for (size_t i = 0; i < p.size(); ++i) {
        cur.push_back(p[i]);
        if ((p[i] == '/' && i > 0) || i + 1 == p.size()) mkdir(cur.c_str(), 0700);
    }
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
}  // namespace

std::string homeDir() {
    if (const char* h = std::getenv("HOME"); h && *h) return h;
    if (passwd* pw = getpwuid(getuid())) return pw->pw_dir;
    return "/";
}

std::string configDir() {
    const char* x = std::getenv("XDG_CONFIG_HOME");
    std::string d = (x && *x) ? std::string(x) + "/burrow" : homeDir() + "/.config/burrow";
    mkdirs(d);
    return d;
}

std::string cacheDir() {
    const char* x = std::getenv("XDG_CACHE_HOME");
    std::string d = (x && *x) ? std::string(x) + "/burrow" : homeDir() + "/.cache/burrow";
    mkdirs(d);
    return d;
}

std::string runtimeDir() {
    const char* x = std::getenv("XDG_RUNTIME_DIR");
    std::string d = (x && *x) ? std::string(x) + "/burrow" : "/tmp/burrow-" + std::to_string(getuid());
    mkdirs(d);
    chmod(d.c_str(), 0700);
    return d;
}

EngineConfig loadEngineConfig() {
    EngineConfig c;
    std::ifstream in(configDir() + "/index.conf");
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
        if (v.rfind("~/", 0) == 0) v = homeDir() + v.substr(1);
        if (k == "root") c.roots.push_back(v);
        else if (k == "exclude") c.excludes.push_back(v);
        else if (k == "sweep") c.sweepSeconds = std::max(10, std::atoi(v.c_str()));
        else if (k == "deep_sweep") c.deepSweepSeconds = std::max(60, std::atoi(v.c_str()));
        else if (k == "watch_home") c.watchHome = v != "0" && v != "false" && v != "no";
        else if (k == "system") c.includeSystem = v == "1" || v == "true" || v == "yes";
        else if (k == "smart_excludes") c.smartExcludes = v != "0" && v != "false" && v != "no";
    }
    return c;
}

ScanOptions scanOptionsFor(const EngineConfig& cfg) {
    ScanOptions o;
    o.roots = cfg.roots.empty() ? defaultRoots(cfg.includeSystem) : cfg.roots;
    o.excludes = defaultExcludes();
    if (cfg.smartExcludes) {
        for (auto& e : defaultHomeExcludes(homeDir())) o.excludes.push_back(e);
        o.excludeNames = defaultExcludeNames();
    }
    // A folder the user asked for wins over a built-in skip that contains it (e.g. a root under /tmp).
    // The user's own excludes always apply.
    if (!cfg.roots.empty())
        o.excludes.erase(std::remove_if(o.excludes.begin(), o.excludes.end(),
                                        [&](const std::string& e) {
                                            for (const std::string& r : cfg.roots)
                                                if (isExcluded(r, {e})) return true;
                                            return false;
                                        }),
                         o.excludes.end());
    for (auto& e : cfg.excludes) o.excludes.push_back(e);
    return o;
}

Engine::Engine(EngineConfig cfg) : cfg_(std::move(cfg)) {
    scan_ = scanOptionsFor(cfg_);
    if (cfg_.snapshotFile.empty()) cfg_.snapshotFile = cacheDir() + "/index.bin";
}

Engine::~Engine() { stop(); }

void Engine::start() {
    if (keeper_.joinable()) return;
    gWakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    keeper_ = std::thread([this] { keeperLoop(); });
}

void Engine::stop() {
    if (!keeper_.joinable()) return;
    stop_ = true;
    prog_.cancel = true;
    if (gWakeFd >= 0) {
        uint64_t one = 1;
        (void)!write(gWakeFd, &one, 8);
    }
    keeper_.join();
    saveSnapshot();
    if (inotify_ >= 0) close(inotify_);
    inotify_ = -1;
}

bool Engine::saveSnapshot() {
    std::string err;
    std::shared_lock<std::shared_mutex> rl(mu_);
    if (ix_.count() == 0 || prog_.running) return false;
    bool ok = ix_.save(cfg_.snapshotFile, err);
    if (ok) {
        snapshotTime_ = nowSeconds();
        dirtySnapshot_ = false;
    } else {
        std::fprintf(stderr, "burrow: %s\n", err.c_str());
    }
    return ok;
}

void Engine::initialLoad() {
    std::string err;
    bool loaded;
    {
        std::unique_lock<std::shared_mutex> wl(mu_);
        loaded = ix_.load(cfg_.snapshotFile, err);
    }
    if (loaded) {
        // Watch first (the snapshot already knows the folders), so live updates work while the
        // catch-up sweep below re-checks every folder.
        watchSetup();
        // Snapshot is from the last run: catch up on what changed since then.
        sweep(ix_, mu_, scan_, false, &stop_);
        lastSweep_ = nowSeconds();
        lastDeep_ = lastSweep_;
        dirtySnapshot_ = true;
        return;
    }
    scanAll(ix_, mu_, scan_, prog_);
    lastSweep_ = lastDeep_ = nowSeconds();
    if (!stop_) saveSnapshot();
    malloc_trim(0);
}

void Engine::addWatch(const std::string& path, int depth) {
    if (inotify_ < 0 || watches_.size() >= 4096 || isExcluded(path, scan_.excludes)) return;
    int wd = inotify_add_watch(inotify_, path.c_str(),
                               IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE | IN_ONLYDIR);
    if (wd < 0) return;
    // A folder that was renamed keeps its watch (same inode, same wd): only its path changes.
    bool known = false;
    for (Watch& w : watches_)
        if (w.wd == wd) {
            w.path = path;
            w.depth = std::max(w.depth, depth);
            known = true;
            break;
        }
    if (!known) watches_.push_back({wd, path, depth});
    if (depth <= 0) return;
    std::shared_lock<std::shared_mutex> rl(mu_);
    uint32_t id = ix_.lookupDir(path);
    if (id == kNone) return;
    std::vector<std::string> subs;
    for (uint32_t c : ix_.children(id))
        if ((ix_.flags[c] & kFlagDir) && !(ix_.flags[c] & (kFlagHidden | kFlagLink | kFlagSkip))) subs.push_back(path + "/" + std::string(ix_.name(c)));
    rl.unlock();
    for (auto& s : subs) addWatch(s, depth - 1);
}

void Engine::watchSetup() {
    if (!cfg_.watchHome || inotify_ >= 0) return;
    inotify_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (inotify_ < 0) return;
    // Home and two levels below it: where people create, download and rename files.
    addWatch(homeDir(), 2);
}

void Engine::handleInotify() {
    alignas(inotify_event) char buf[16384];
    for (;;) {
        ssize_t n = read(inotify_, buf, sizeof buf);
        if (n <= 0) break;
        for (char* p = buf; p < buf + n;) {
            auto* ev = reinterpret_cast<inotify_event*>(p);
            p += sizeof(inotify_event) + ev->len;
            if (ev->mask & IN_Q_OVERFLOW) {
                // Events were dropped: re-check every watched folder.
                std::lock_guard<std::mutex> lk(wakeMu_);
                for (const Watch& w : watches_) dirty_.insert(w.path);
                continue;
            }
            for (size_t k = 0; k < watches_.size(); ++k) {
                Watch& w = watches_[k];
                if (w.wd != ev->wd) continue;
                if (ev->mask & IN_IGNORED) {  // the folder itself is gone; its parent's watch saw that
                    watches_.erase(watches_.begin() + long(k));
                    break;
                }
                {
                    std::lock_guard<std::mutex> lk(wakeMu_);
                    dirty_.insert(w.path);
                }
                // A folder made or moved in here: watch it too (and fix the paths of a renamed one).
                // Same rules as the startup watches: no dot-folders, no build/cache folders.
                if ((ev->mask & IN_ISDIR) && (ev->mask & (IN_CREATE | IN_MOVED_TO)) && w.depth > 0 && ev->len > 0 &&
                    ev->name[0] != '.' &&
                    std::find(scan_.excludeNames.begin(), scan_.excludeNames.end(), ev->name) == scan_.excludeNames.end())
                    newDirs_.emplace_back(w.path + "/" + ev->name, w.depth - 1);
                break;
            }
        }
    }
}

void Engine::keeperLoop() {
    setpriority(PRIO_PROCESS, pid_t(syscall(SYS_gettid)), 10);  // scans never compete with the user
    initialLoad();
    watchSetup();
    while (!stop_) {
        pollfd fds[2] = {{gWakeFd, POLLIN, 0}, {inotify_, POLLIN, 0}};
        int nf = inotify_ >= 0 ? 2 : 1;
        poll(fds, nf, 500);
        if (stop_) break;
        if (fds[0].revents & POLLIN) {
            uint64_t v;
            (void)!read(gWakeFd, &v, 8);
        }
        if (nf == 2 && (fds[1].revents & POLLIN)) {
            handleInotify();
            usleep(150 * 1000);  // let a burst of events (an unpacked archive) settle
            handleInotify();
        }
        if (rebuild_.exchange(false)) {
            {
                std::unique_lock<std::shared_mutex> wl(mu_);
                ix_.clear();
            }
            prog_.entries = 0;
            prog_.dirs = 0;
            scanAll(ix_, mu_, scan_, prog_);
            saveSnapshot();
            malloc_trim(0);
        }
        std::set<std::string> dirty;
        {
            std::lock_guard<std::mutex> lk(wakeMu_);
            dirty.swap(dirty_);
        }
        for (const std::string& d : dirty) {
            std::string p = d;
            for (;;) {
                uint32_t id;
                {
                    std::shared_lock<std::shared_mutex> rl(mu_);
                    id = ix_.lookupDir(p);
                }
                if (id != kNone) {
                    std::unique_lock<std::shared_mutex> wl(mu_);
                    RescanStats s = rescanDir(ix_, id, p, scan_);
                    if (s.added || s.removed || s.updated) dirtySnapshot_ = true;
                    break;
                }
                size_t slash = p.rfind('/');
                if (slash == std::string::npos || slash == 0) break;
                p.resize(slash);  // not indexed yet: rescan the nearest indexed parent
            }
        }
        // After the rescans above the index knows the new folders, so their subfolders can be watched too.
        std::vector<std::pair<std::string, int>> fresh;
        fresh.swap(newDirs_);
        for (auto& [path, depth] : fresh) {
            addWatch(path, depth);
            // Files made between the rescan above and this watch raised no event: look once more.
            std::lock_guard<std::mutex> lk(wakeMu_);
            dirty_.insert(path);
        }
        uint32_t now = nowSeconds();
        if (now - lastSweep_ >= uint32_t(cfg_.sweepSeconds)) {
            bool deep = now - lastDeep_ >= uint32_t(cfg_.deepSweepSeconds);
            RescanStats s = sweep(ix_, mu_, scan_, deep, &stop_);
            if (s.added || s.removed || s.updated) dirtySnapshot_ = true;
            lastSweep_ = nowSeconds();
            if (deep) lastDeep_ = lastSweep_;
        }
        bool compacted = false;
        {
            std::unique_lock<std::shared_mutex> wl(mu_);
            if (ix_.dead > 20000 && ix_.dead > ix_.count() / 10) {
                ix_.compact();
                compacted = true;
            }
        }
        if (compacted) malloc_trim(0);
        if (dirtySnapshot_ && now - snapshotTime_ > 300) saveSnapshot();
    }
}

Page Engine::search(const std::string& text, SortKey sort, bool desc, size_t offset, size_t limit,
                    const std::string& scopeDir) {
    Page page;
    Query q = parseQuery(text, homeDir(), std::time(nullptr));
    std::shared_lock<std::shared_mutex> rl(mu_);
    if (!scopeDir.empty()) {
        Term t;
        t.kind = TermKind::In;
        t.text = scopeDir;
        q.all.push_back({t});
    }
    bindQuery(q, ix_);
    page.error = q.error;
    if (q.all.empty()) return page;
    SearchResult r = runSearch(ix_, q, sort, desc, offset, limit);
    page.total = r.total;
    page.ms = r.ms;
    page.fuzzy = r.fuzzy;
    page.rows.reserve(r.hits.size());
    for (const Hit& h : r.hits) {
        Row row;
        ix_.appendPath(h.id, row.path);
        row.size = ix_.sizeOf(h.id);
        row.mtime = ix_.mtime[h.id];
        row.flags = ix_.flags[h.id];
        row.score = h.score;
        page.rows.push_back(std::move(row));
    }
    return page;
}

void Engine::content(const std::string& text, const std::string& scopeDir, const std::atomic<bool>& cancel,
                     const std::function<void(ContentHit&&)>& onHit, uint64_t* scanned) {
    Query q = parseQuery(text, homeDir(), std::time(nullptr));
    if (q.content.empty()) return;
    std::vector<std::string> paths;
    {
        std::shared_lock<std::shared_mutex> rl(mu_);
        std::string scope = scopeDir;
        bool hasNameTerms = !q.all.empty();
        if (scope.empty() && !hasNameTerms) scope = homeDir();
        if (!scope.empty()) {
            Term t;
            t.kind = TermKind::In;
            t.text = scope;
            q.all.push_back({t});
        }
        q.hideHidden = q.hideHidden || !hasNameTerms;
        bindQuery(q, ix_);
        for (uint32_t id : allMatches(ix_, q, 200000)) paths.push_back(ix_.path(id));
    }
    std::atomic<uint64_t> n{0};
    contentSearch(paths, q.content, q.caseSensitive, cancel, onHit, &n);
    if (scanned) *scanned = n;
}

void Engine::touch(const std::string& dir) {
    {
        std::lock_guard<std::mutex> lk(wakeMu_);
        dirty_.insert(dir);
    }
    if (gWakeFd >= 0) {
        uint64_t one = 1;
        (void)!write(gWakeFd, &one, 8);
    }
}

void Engine::rebuild() {
    rebuild_ = true;
    touch("/");
}

EngineStatus Engine::status() {
    EngineStatus s;
    std::shared_lock<std::shared_mutex> rl(mu_);
    s.entries = ix_.liveCount();
    for (size_t i = 0; i < ix_.count(); ++i) {
        if (ix_.flags[i] & kFlagDead) continue;
        if (ix_.flags[i] & kFlagDir) ++s.folders;
        else ++s.files;
    }
    s.memoryBytes = ix_.memoryBytes();
    s.scanning = prog_.running;
    s.scanned = prog_.entries;
    s.lastSweep = lastSweep_;
    s.snapshotTime = snapshotTime_;
    for (uint32_t r : ix_.roots()) s.roots.emplace_back(ix_.name(r));
    s.watches = int(watches_.size());
    return s;
}

}  // namespace burrow
