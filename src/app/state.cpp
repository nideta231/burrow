#include "app/columns.h"
#include "app/state.h"

#include <SDL3/SDL.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>

#include "fs/fmt.h"
#include "fs/launch.h"
#include "fs/mime.h"
#include "index/engine.h"
#include "imgui_internal.h"
#include "ui/theme.h"

namespace app {

const char* kTrashUri = "trash:///";

namespace fsx = burrow::fs;

namespace {

struct LoadResult {
    uint64_t gen;
    std::string path;
    fsx::Listing listing;
    std::vector<fsx::TrashItem> trash;
    fsx::DiskSpace space;
};
std::mutex gLoadMu;
std::vector<LoadResult> gLoaded;
uint64_t gNextGen = 1;

double mono() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

Item fromEntry(const std::string& dir, const fsx::FileEntry& e) {
    Item it;
    it.name = e.name;
    it.path = fsx::joinPath(dir, e.name);
    it.size = e.size;
    it.mtime = e.mtime;
    it.atime = e.atime;
    it.btime = e.btime;
    it.mode = e.mode;
    it.uid = e.uid;
    it.gid = e.gid;
    it.dir = e.dir;
    it.link = e.link;
    it.broken = e.broken;
    it.hidden = e.hidden;
    it.children = e.children;
    it.kind = fsx::kindFor(e.name, e.dir);
    it.ext = e.dir ? "" : fsx::extensionOf(e.name);
    return it;
}

void startLoad(App& a, Pane& p) {
    p.loading = true;
    p.loadGen = gNextGen++;
    p.error.clear();
    uint64_t gen = p.loadGen;
    std::string path = p.path;
    bool showHidden = a.settings.showHidden;
    auto wake = a.wake;
    std::thread([gen, path, wake, showHidden] {
        LoadResult r;
        r.gen = gen;
        r.path = path;
        if (path == kTrashUri) {
            r.trash = fsx::listTrash();
        } else {
            fsx::listDir(path, r.listing);
            for (auto& e : r.listing.entries)
                if (e.dir && !e.link && r.listing.entries.size() < 4000) e.children = fsx::countChildren(fsx::joinPath(path, e.name), showHidden);
            r.space = fsx::diskSpace(path);
        }
        {
            std::lock_guard<std::mutex> lk(gLoadMu);
            gLoaded.push_back(std::move(r));
        }
        if (wake) wake();
    }).detach();
}

void watchFolder(App& a, Pane& p) {
    if (a.inotifyFd < 0 || p.path == kTrashUri || p.watchPath == p.path) return;
    p.watchPath = p.path;
    int wd = inotify_add_watch(a.inotifyFd, p.path.c_str(),
                               IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE | IN_ATTRIB |
                                   IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR);
    if (wd >= 0) a.watchByWd[wd] = p.path;
}

void applyLoad(App& a, Pane& p, LoadResult& r) {
    p.loading = false;
    p.items.clear();
    p.trash = std::move(r.trash);
    p.space = r.space;
    if (r.path == kTrashUri) {
        for (size_t i = 0; i < p.trash.size(); ++i) {
            const auto& t = p.trash[i];
            Item it;
            it.name = fsx::baseName(t.originalPath);
            it.path = t.trashedPath;
            it.folder = fsx::parentPath(t.originalPath);
            it.size = t.size;
            it.mtime = t.deletedAt;
            it.dir = t.dir;
            it.kind = fsx::kindFor(it.name, t.dir);
            it.ext = t.dir ? "" : fsx::extensionOf(it.name);
            it.trashIndex = int(i);
            p.items.push_back(std::move(it));
        }
    } else {
        p.error = r.listing.errorText;
        for (auto& e : r.listing.entries) {
            if (e.hidden && !a.settings.showHidden) continue;
            p.items.push_back(fromEntry(r.path, e));
        }
    }
    if (!p.filter.empty()) {
        std::string f = p.filter;
        for (char& c : f) c = char(std::tolower((unsigned char)c));
        p.items.erase(std::remove_if(p.items.begin(), p.items.end(),
                                     [&](const Item& it) {
                                         std::string n = it.name;
                                         for (char& c : n) c = char(std::tolower((unsigned char)c));
                                         return n.find(f) == std::string::npos;
                                     }),
                      p.items.end());
    }
    sortItems(a, p.items);
    // Keep the selection that still exists; pick up "select after load" requests.
    std::set<std::string> keep;
    for (auto& it : p.items)
        if (p.selected.count(it.path)) keep.insert(it.path);
    p.selected = keep;
    if (!p.selectAfterLoad.empty() && findItem(p, p.selectAfterLoad)) {
        p.selected = {p.selectAfterLoad};
        p.focus = p.anchor = p.selectAfterLoad;
        p.scrollToFocus = true;
        p.selectAfterLoad.clear();
    }
    if (!p.selectManyAfterLoad.empty()) {
        std::set<std::string> s;
        for (auto& x : p.selectManyAfterLoad)
            if (findItem(p, x)) s.insert(x);
        if (!s.empty()) {
            p.selected = s;
            p.focus = p.anchor = *s.begin();
            p.scrollToFocus = true;
        }
        p.selectManyAfterLoad.clear();
    }
    if (!p.focus.empty() && !findItem(p, p.focus)) p.focus.clear();
    watchFolder(a, p);
}

std::string queryFor(App& a, Pane& p) {
    SearchState& s = p.search;
    std::string q;
    if (s.contents) {
        std::string t = s.text;
        t.erase(std::remove(t.begin(), t.end(), '"'), t.end());
        q = "content:\"" + t + "\"";
    } else {
        q = s.text;
    }
    static const char* kinds[] = {"", "type:folder", "doc:", "pic:", "video:", "audio:", "code:", "zip:"};
    static const char* whens[] = {"", "dm:today", "dm:week", "dm:month", "dm:year"};
    if (s.kind > 0 && s.kind < 8) q += std::string(" ") + kinds[s.kind];
    if (s.when > 0 && s.when < 5) q += std::string(" ") + whens[s.when];
    bool mentionsHidden = s.text.find("hidden:") != std::string::npos || (!s.text.empty() && s.text[0] == '.');
    if (a.settings.searchHideHidden && !mentionsHidden) q += " hidden:no";
    return q;
}

void rememberSearch(App& a, const std::string& text) {
    if (text.size() < 2) return;
    std::vector<std::string> list;
    std::string cur;
    for (char c : a.settings.recentSearches + "\x1f") {
        if (c == '\x1f') {
            if (!cur.empty() && cur != text) list.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    list.insert(list.begin(), text);
    if (list.size() > 8) list.resize(8);
    std::string out;
    for (auto& s : list) out += (out.empty() ? "" : "\x1f") + s;
    a.settings.recentSearches = out;
}

void watchThread(App* a) {
    alignas(inotify_event) char buf[8192];
    for (;;) {
        ssize_t n = read(a->inotifyFd, buf, sizeof buf);
        if (n <= 0) {
            if (a->quit) return;
            if (errno == EINTR) continue;
            return;
        }
        // Mark the folders that changed; the UI reloads them (debounced) in ui::frame().
        SDL_Event ev{};
        ev.type = SDL_EVENT_USER + 1;
        std::string* changed = new std::string();
        for (char* q = buf; q < buf + n;) {
            auto* e = reinterpret_cast<inotify_event*>(q);
            *changed += std::to_string(e->wd) + ",";
            q += sizeof(inotify_event) + e->len;
        }
        ev.user.data1 = changed;
        SDL_PushEvent(&ev);
    }
}

}  // namespace

ViewMode viewMode(const App& a) {
    if (a.settings.view == "grid") return ViewMode::Grid;
    if (a.settings.view == "compact") return ViewMode::Compact;
    return ViewMode::Details;
}

void sortItems(App& a, std::vector<Item>& v) {
    const Settings& s = a.settings;
    std::stable_sort(v.begin(), v.end(), [&](const Item& x, const Item& y) {
        if (s.foldersFirst && x.dir != y.dir) return x.dir;
        int c = compareCells(x, y, s.sort);
        if (c == 0) c = fsx::naturalCompare(x.name, y.name);
        return s.sortDesc ? c > 0 : c < 0;
    });
}

// Search results: no folders first, or "biggest first" would start with every folder.
void sortSearch(App& a, Pane& p) {
    if (p.search.sort.empty()) return;
    std::stable_sort(p.items.begin(), p.items.end(), [&](const Item& x, const Item& y) {
        int c = compareCells(x, y, p.search.sort);
        return p.search.sortDesc ? c > 0 : c < 0;
    });
}

std::string displayName(App& a, const std::string& path) {
    if (path == kTrashUri) return "Trash";
    if (path == a.home) return "Home";
    if (path == "/") return "Computer";
    for (auto& d : a.drives)
        if (!d.path.empty() && d.path == path && d.path != "/") return d.label;
    return fsx::baseName(path);
}

void init(App& a, const std::vector<std::string>& open) {
    a.home = burrow::homeDir();
    a.settings.load();
    a.now = mono();
    a.inotifyFd = inotify_init1(IN_CLOEXEC);
    if (a.inotifyFd >= 0 && !a.selftest) a.watchThread = std::thread(watchThread, &a);
    std::vector<std::string> paths;
    for (auto& p : open) {
        std::string n = fsx::normalizePath(p, a.home);
        if (fsx::isDirectory(n)) paths.push_back(n);
        else if (fsx::exists(n)) paths.push_back(fsx::parentPath(n));
    }
    if (paths.empty() && a.settings.restoreTabs && !a.settings.lastTabs.empty() && !a.selftest) {
        std::string cur;
        for (char c : a.settings.lastTabs + "\x1f") {
            if (c == '\x1f') {
                if (!cur.empty() && (cur == kTrashUri || fsx::isDirectory(cur))) paths.push_back(cur);
                cur.clear();
            } else {
                cur.push_back(c);
            }
        }
    }
    if (paths.empty()) paths.push_back(a.home);
    for (auto& p : paths) newTab(a, p);
    a.activeTab = 0;
    refreshPlaces(a, true);
    if (!a.selftest) {
        a.searcher.start(a.wake);
        a.thumbs.start(a.wake);
    }
    a.jobs.onChange = a.wake;
    a.jobs.onTouched = [&a](const std::string& dir) {
        if (!a.selftest) a.searcher.touch(dir);
    };
}

void shutdown(App& a) {
    std::string tabs;
    for (auto& t : a.tabs) tabs += (tabs.empty() ? "" : "\x1f") + t.panes[0].path;
    a.settings.lastTabs = tabs;
    a.settings.save();
    a.quit = true;
    if (a.inotifyFd >= 0) {
        close(a.inotifyFd);
        a.inotifyFd = -1;
    }
    if (a.watchThread.joinable()) a.watchThread.detach();
    a.searcher.stop();
    a.thumbs.stop();
}

void refreshPlaces(App& a, bool drivesToo) {
    a.places = fsx::standardPlaces();
    a.bookmarks = fsx::bookmarks();
    a.trashCount = fsx::trashCount();
    if (drivesToo) {
        a.drives = fsx::drives();
        a.drivesAt = mono();
    }
}

void newTab(App& a, const std::string& path) {
    Tab t;
    a.tabs.push_back(std::move(t));
    a.activeTab = int(a.tabs.size()) - 1;
    navigate(a, a.tabs.back().panes[0], path, false);
}

void openInTab(App& a, const std::string& path, const std::string& label) {
    int keep = a.activeTab;
    newTab(a, path);
    a.activeTab = keep;
    toast(a, "Opened " + label + " in a new tab");
}

void closeTab(App& a, int i) {
    if (i < 0 || i >= int(a.tabs.size())) return;
    if (a.tabs.size() == 1) {  // closing the last tab closes the window, like a browser
        a.quit = true;
        return;
    }
    a.closedTabs.push_back(a.tabs[size_t(i)].panes[0].path);
    if (a.closedTabs.size() > 20) a.closedTabs.erase(a.closedTabs.begin());
    a.tabs.erase(a.tabs.begin() + i);
    if (a.activeTab >= int(a.tabs.size())) a.activeTab = int(a.tabs.size()) - 1;
    else if (a.activeTab > i) --a.activeTab;
}

void reopenTab(App& a) {
    while (!a.closedTabs.empty()) {
        std::string path = a.closedTabs.back();
        a.closedTabs.pop_back();
        if (path != kTrashUri && !fsx::isDirectory(path)) continue;
        newTab(a, path);
        return;
    }
    toast(a, "No closed tab to reopen");
}

void moveTab(App& a, int dir) {
    int to = a.activeTab + dir;
    if (to < 0 || to >= int(a.tabs.size())) return;
    std::swap(a.tabs[size_t(a.activeTab)], a.tabs[size_t(to)]);
    a.activeTab = to;
}

void newWindow(App& a, const std::string& path) {
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe);
    std::string bin = n > 0 ? std::string(exe, size_t(n)) : "burrow";
    size_t gone = bin.rfind(" (deleted)");  // updated while running: the new file has the same path
    if (gone != std::string::npos) bin.resize(gone);
    std::string err;
    if (!fsx::spawnDetached({bin, path == kTrashUri ? a.home : path}, "", err)) toast(a, err, "", nullptr, true);
}

void toggleSplit(App& a) {
    Tab& t = a.tab();
    t.split = !t.split;
    if (t.split) {
        if (t.panes[1].path.empty()) navigate(a, t.panes[1], t.panes[0].path, false);
        t.active = 1;
    } else {
        if (t.active == 1) {
            std::swap(t.panes[0], t.panes[1]);
        }
        t.active = 0;
    }
}

void navigate(App& a, Pane& p, const std::string& path0, bool record) {
    std::string path = path0 == kTrashUri ? path0 : fsx::normalizePath(path0, a.home);
    p.usage.reset();  // going anywhere closes the disk usage view
    if (record && !p.path.empty() && p.path != path) {
        p.back.push_back(p.path);
        if (p.back.size() > 64) p.back.erase(p.back.begin());
        p.forward.clear();
    }
    if (!p.path.empty()) p.scrollMemory[p.path] = -1;  // filled by the view with the real offset
    std::string from = p.path;
    p.path = path;
    p.selected.clear();
    p.renaming.clear();
    p.filter.clear();
    p.filterOpen = false;
    if (p.search.active) {
        p.search = SearchState();
        if (!a.selftest) a.searcher.cancel();
    }
    // Going up selects the folder we came from, like every file manager does.
    if (!from.empty() && fsx::parentPath(from) == path) p.selectAfterLoad = from;
    p.focus.clear();
    p.scrollTo = 0;
    auto it = p.scrollMemory.find(path);
    if (it != p.scrollMemory.end() && it->second >= 0) p.scrollTo = it->second;
    p.shownAt = a.now;
    a.thumbs.forgetQueue();
    startLoad(a, p);
    a.pathEditing = false;
}

void goBack(App& a, Pane& p) {
    if (p.back.empty()) return;
    std::string to = p.back.back();
    p.back.pop_back();
    p.forward.push_back(p.path);
    std::string cur = p.path;
    navigate(a, p, to, false);
    if (fsx::isUnderPath(cur, to)) p.selectAfterLoad = cur.substr(0, cur.find('/', to.size() + 1));
}

void goForward(App& a, Pane& p) {
    if (p.forward.empty()) return;
    std::string to = p.forward.back();
    p.forward.pop_back();
    p.back.push_back(p.path);
    navigate(a, p, to, false);
}

void goUp(App& a, Pane& p) {
    if (p.search.active) {
        stopSearch(a, p);
        return;
    }
    if (p.path == kTrashUri) {
        navigate(a, p, a.home);
        return;
    }
    if (p.path == "/") return;
    navigate(a, p, fsx::parentPath(p.path));
}

void reload(App& a, Pane& p) {
    if (p.search.active) {
        p.search.dirty = true;
        return;
    }
    startLoad(a, p);
}

void openItem(App& a, Pane& p, const Item& it, bool inNewTab) {
    if (it.trashIndex >= 0) {
        toast(a, "Restore it first to open it", "Restore", [&a] { restoreSelection(a, a.pane()); });
        return;
    }
    if (it.dir) {
        if (inNewTab) {
            int keep = a.activeTab;
            newTab(a, it.path);
            a.activeTab = keep;
            toast(a, "Opened " + it.name + " in a new tab");
        } else {
            navigate(a, p, it.path);
        }
        return;
    }
    std::string mime = fsx::mimeForPath(it.path, false);
    bool program = (it.mode & 0111) && (mime == "application/x-executable" || mime == "application/x-sharedlib" ||
                                         mime == "application/vnd.appimage" || mime == "application/x-shellscript");
    if (program) {
        toast(a, "Burrow doesn't run programs. Open a terminal here to start it.", "Terminal",
              [&a] { openTerminalHere(a, a.pane()); });
        return;
    }
    std::string err;
    if (!fsx::openPath(it.path, false, err)) toast(a, err, "Open with…", [&a, it] { openWithDialog(a, {it.path}); }, true);
}

// ---- selection ----

std::vector<std::string> selection(const Pane& p) {
    std::vector<std::string> v;
    for (auto& it : p.items)
        if (p.selected.count(it.path)) v.push_back(it.path);
    return v;
}

std::vector<const Item*> selectedItems(const Pane& p) {
    std::vector<const Item*> v;
    for (auto& it : p.items)
        if (p.selected.count(it.path)) v.push_back(&it);
    return v;
}

const Item* findItem(const Pane& p, const std::string& path) {
    for (auto& it : p.items)
        if (it.path == path) return &it;
    return nullptr;
}

void selectOnly(Pane& p, const std::string& path) {
    p.selected = {path};
    p.focus = p.anchor = path;
}

void selectAll(Pane& p) {
    for (auto& it : p.items) p.selected.insert(it.path);
}

void moveFocus(Pane& p, int delta, bool extend, bool select) {
    if (p.items.empty()) return;
    int cur = -1;
    for (size_t i = 0; i < p.items.size(); ++i)
        if (p.items[i].path == p.focus) cur = int(i);
    int count = int(p.items.size());
    // Without a cursor Down starts at the top and Up at the bottom, but Home (-count) still means the top.
    bool jump = std::abs(delta) >= count;
    int next = cur < 0 ? ((delta > 0) != jump ? 0 : count - 1) : cur + delta;
    next = std::clamp(next, 0, int(p.items.size()) - 1);
    p.focus = p.items[size_t(next)].path;
    p.scrollToFocus = true;
    if (extend) {
        if (p.anchor.empty()) p.anchor = cur >= 0 ? p.items[size_t(cur)].path : p.focus;
        int ai = 0;
        for (size_t i = 0; i < p.items.size(); ++i)
            if (p.items[i].path == p.anchor) ai = int(i);
        p.selected.clear();
        for (int i = std::min(ai, next); i <= std::max(ai, next); ++i) p.selected.insert(p.items[size_t(i)].path);
    } else if (select) {
        p.selected = {p.focus};
        p.anchor = p.focus;
    }
}

void invertSelection(Pane& p) {
    std::set<std::string> now;
    for (auto& it : p.items)
        if (!p.selected.count(it.path)) now.insert(it.path);
    p.selected.swap(now);
}

// ---- search ----

void startSearch(App& a, Pane& p) {
    p.usage.reset();
    if (!p.search.active) {
        p.search = SearchState();
        p.search.active = true;
        p.selected.clear();
        p.focus.clear();
    }
    a.searchFocusReq = true;
}

void stopSearch(App& a, Pane& p) {
    if (!p.search.active) return;
    if (ImGui::GetCurrentContext()) ImGui::ClearActiveID();  // leave the search box, or it would restart the search
    rememberSearch(a, p.search.text);
    p.search = SearchState();
    if (!a.selftest) a.searcher.cancel();
    p.selected.clear();
    p.shownAt = a.now;
    startLoad(a, p);
}

void searchChanged(App& a, Pane& p) {
    p.search.dirty = true;
    p.search.typedAt = a.now;
}

// ---- toasts ----

void toast(App& a, const std::string& text, const std::string& action, std::function<void()> fn, bool error,
           double seconds) {
    Toast t;
    t.id = a.nextToast++;
    t.text = text;
    t.action = action;
    t.onAction = std::move(fn);
    t.error = error;
    t.born = a.now;
    t.until = a.now + (action.empty() ? std::min(seconds, 4.0) : seconds);
    a.toasts.push_back(std::move(t));
    if (a.toasts.size() > 3) a.toasts.erase(a.toasts.begin());
}

void applyView(App& a) {
    for (auto& t : a.tabs)
        for (int i = 0; i < (t.split ? 2 : 1); ++i)
            if (!t.panes[i].search.active) startLoad(a, t.panes[i]);
}

// ---- per frame ----

void frame(App& a) {
    a.now = mono();
    // Folder listings that finished.
    std::vector<LoadResult> done;
    {
        std::lock_guard<std::mutex> lk(gLoadMu);
        done.swap(gLoaded);
    }
    for (auto& r : done)
        for (auto& t : a.tabs)
            for (auto& p : t.panes)
                if (p.loadGen == r.gen) applyLoad(a, p, r);
    // Folders changed on disk (inotify) -> reload the panes showing them.
    for (auto& t : a.tabs)
        for (auto& p : t.panes)
            if (p.needsReload && !p.loading && p.renaming.empty()) {
                p.needsReload = false;
                if (!p.search.active) startLoad(a, p);
            }
    // Searches: send when typing pauses (60 ms names, 350 ms contents).
    for (auto& t : a.tabs) {
        for (int i = 0; i < 2; ++i) {
            Pane& p = t.panes[i];
            SearchState& s = p.search;
            if (!s.active || a.selftest) continue;
            double wait = s.contents ? 0.35 : 0.06;
            if (s.dirty && a.now - s.typedAt >= wait) {
                s.dirty = false;
                bool empty = s.text.find_first_not_of(' ') == std::string::npos && s.kind == 0 && s.when == 0;
                if (empty) {
                    s.waiting = false;
                    p.items.clear();
                    s.total = 0;
                    a.searcher.cancel();
                    continue;
                }
                SearchRequest r;
                r.query = queryFor(a, p);
                r.scope = (s.scope == 1 && p.path != kTrashUri) ? p.path : "";
                r.content = s.contents;
                r.limit = 600;
                // Sorted by the index itself where it can: the 600 biggest of all matches, not of the best 600.
                const std::string& by = s.sort;
                if (!s.contents && !by.empty()) {
                    r.sort = by == "name" ? burrow::SortKey::Name : by == "size" ? burrow::SortKey::Size
                             : by == "modified" ? burrow::SortKey::Modified : burrow::SortKey::Relevance;
                    r.desc = s.sortDesc;
                }
                s.gen = a.searcher.submit(r);
                s.sentAt = a.now;
                s.waiting = true;
                s.contentDone = !s.contents;
                s.words.clear();
                std::string w;
                for (char c : s.text + " ") {
                    if (c == ' ' || c == '|') {
                        if (!w.empty() && w.find(':') == std::string::npos && w[0] != '!' && w.find('*') == std::string::npos)
                            s.words.push_back(w);
                        w.clear();
                    } else {
                        w.push_back(char(std::tolower((unsigned char)c)));
                    }
                }
            }
        }
    }
    SearchAnswer ans;
    if (!a.selftest && a.searcher.poll(ans)) {
        for (auto& t : a.tabs)
            for (auto& p : t.panes) {
                SearchState& s = p.search;
                if (!s.active || s.gen != ans.gen) continue;
                s.waiting = false;
                s.error = ans.ok ? ans.page.error : ans.error;
                s.total = ans.page.total;
                s.ms = ans.page.ms;
                s.fuzzy = ans.page.fuzzy;
                s.contentDone = ans.contentDone || !s.contents;
                s.contentScanned = ans.contentScanned;
                std::vector<Item> items;
                if (s.contents) {
                    for (auto& h : ans.contentHits) {
                        fsx::FileEntry e;
                        if (!fsx::statEntry(h.path, e)) continue;
                        Item it = fromEntry(fsx::parentPath(h.path), e);
                        it.folder = fsx::parentPath(h.path);
                        it.line = h.line;
                        it.snippet = h.snippet;
                        items.push_back(std::move(it));
                    }
                    s.total = items.size();
                } else {
                    bool stat = needsStat(a, p);
                    for (auto& r : ans.page.rows) {
                        Item it;
                        it.path = r.path;
                        it.name = fsx::baseName(r.path);
                        it.folder = fsx::parentPath(r.path);
                        it.size = r.size;
                        it.mtime = r.mtime;
                        it.dir = r.flags & burrow::kFlagDir;
                        it.link = r.flags & burrow::kFlagLink;
                        it.hidden = r.flags & burrow::kFlagHidden;
                        it.kind = fsx::kindFor(it.name, it.dir);
                        it.ext = it.dir ? "" : fsx::extensionOf(it.name);
                        fsx::FileEntry e;
                        if (stat && fsx::statEntry(r.path, e)) {
                            it.mode = e.mode;
                            it.uid = e.uid;
                            it.gid = e.gid;
                            it.atime = e.atime;
                            it.btime = e.btime;
                        }
                        items.push_back(std::move(it));
                    }
                }
                bool firstPage = p.items.empty();
                p.items = std::move(items);
                sortSearch(a, p);
                if (firstPage) p.shownAt = a.now;
            }
    }
    // Jobs: finished ones become toasts with Undo.
    for (auto& j : a.jobs.jobs()) {
        fsx::JobState st = j->state;
        if (st != fsx::JobState::Done && st != fsx::JobState::Failed && st != fsx::JobState::Cancelled) continue;
        if (j->finishedAt == 0) continue;
        UndoStep u;
        u.pairs = j->done;
        u.trashed = j->trashed;
        size_t n = j->done.size();
        std::string what = n == 1 ? "\"" + fsx::baseName(j->done[0].first.empty() ? j->done[0].second : j->done[0].first) + "\""
                                  : fsx::plural(n, "item", "items");
        std::string msg;
        bool undoable = n > 0;
        switch (j->kind) {
            case fsx::JobKind::Copy: u.kind = UndoStep::Copy; msg = "Copied " + what + " to " + displayName(a, j->dest); break;
            case fsx::JobKind::Move: u.kind = UndoStep::Move; msg = "Moved " + what + " to " + displayName(a, j->dest); break;
            case fsx::JobKind::Trash: u.kind = UndoStep::Trash; msg = "Moved " + what + " to Trash"; break;
            case fsx::JobKind::Delete: msg = "Deleted " + what + " forever"; undoable = false; break;
            case fsx::JobKind::Restore: msg = "Restored " + what; undoable = false; break;
            case fsx::JobKind::Extract: u.kind = UndoStep::Create; msg = "Extracted " + what; break;
            case fsx::JobKind::Compress: u.kind = UndoStep::Create; msg = "Created " + fsx::baseName(j->dest); break;
        }
        if (st == fsx::JobState::Cancelled) msg = "Stopped: " + j->title();
        if (undoable && st != fsx::JobState::Cancelled) {
            u.label = msg;
            pushUndo(a, u);
            toast(a, msg, "Undo", [&a] { undoLast(a); }, false, 7.0);
        } else if (st != fsx::JobState::Failed) {
            toast(a, msg);
        }
        if (st == fsx::JobState::Failed) {
            std::string e;
            {
                std::lock_guard<std::mutex> lk(j->mu);
                e = j->error;
                if (j->failures.size() > 1) e += " (+" + std::to_string(j->failures.size() - 1) + " more)";
            }
            toast(a, e, "", nullptr, true, 8.0);
        }
        // Select what arrived (paste, extract, compress, restore) in panes showing that folder.
        for (auto& t : a.tabs)
            for (auto& p : t.panes) {
                std::vector<std::string> got;
                for (auto& [from, to] : j->done)
                    if (!to.empty() && fsx::parentPath(to) == p.path) got.push_back(to);
                if (!got.empty()) p.selectManyAfterLoad = got;
                if (!p.search.active && (p.path == j->dest || p.path == fsx::parentPath(j->dest) || p.path == kTrashUri ||
                                         std::any_of(j->sources.begin(), j->sources.end(),
                                                     [&](auto& s) { return fsx::parentPath(s) == p.path; }) ||
                                         !got.empty()))
                    startLoad(a, p);
            }
        if (j->kind == fsx::JobKind::Trash || j->kind == fsx::JobKind::Restore || j->kind == fsx::JobKind::Delete)
            a.trashCount = fsx::trashCount();
        usageJobFinished(a, *j);
        a.jobs.forget(j->id);
    }
    // Toasts expire.
    a.toasts.erase(std::remove_if(a.toasts.begin(), a.toasts.end(), [&](const Toast& t) { return a.now > t.until + 0.3; }),
                   a.toasts.end());
    // Drives change rarely: re-read every 8 s (USB sticks plugged in).
    if (a.now - a.drivesAt > 8.0 && !a.selftest) refreshPlaces(a, true);
    a.thumbs.uploadPending();
}

double nextWake(App& a) {
    double t = 1e18;
    for (auto& to : a.toasts) t = std::min(t, to.until + 0.35);
    for (auto& tb : a.tabs)
        for (auto& p : tb.panes)
            if (p.search.dirty) t = std::min(t, p.search.typedAt + (p.search.contents ? 0.36 : 0.07));
    if (a.jobs.anyActive()) t = std::min(t, a.now + 0.2);
    t = std::min(t, a.drivesAt + 8.1);
    return t;
}

}  // namespace app
