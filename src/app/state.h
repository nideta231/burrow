// Everything the window shows: tabs, panes (folder or search results), selection, clipboard,
// undo, toasts and dialogs. Drawing lives in shell/fileview/sidebar/preview/dialogs.cpp.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "app/searcher.h"
#include "app/settings.h"
#include "fs/dir.h"
#include "fs/launch.h"
#include "fs/mime.h"
#include "fs/ops.h"
#include "fs/places.h"
#include "fs/thumbs.h"
#include "fs/trash.h"

namespace app {

enum class ViewMode { Details, Grid, Compact };
extern const char* kTrashUri;  // "trash:///"

// One row of a pane: a folder entry, a search hit or a Trash item.
struct Item {
    std::string name;
    std::string path;     // absolute
    std::string folder;   // search hits / trash: where it lives (or lived)
    uint64_t size = 0;
    int64_t mtime = 0;
    uint32_t mode = 0;
    bool dir = false, link = false, broken = false, hidden = false;
    int children = -1;
    burrow::fs::FileKind kind = burrow::fs::FileKind::Other;
    std::string ext;
    // search
    int line = 0;          // content match line
    std::string snippet;   // content match text
    int trashIndex = -1;
};

struct SearchState {
    bool active = false;
    std::string text;           // what the user typed
    int scope = 0;              // 0 everywhere, 1 this folder
    int kind = 0;               // 0 all, 1 folders, 2 documents, 3 pictures, 4 videos, 5 audio, 6 code, 7 archives
    int when = 0;               // 0 any, 1 today, 2 week, 3 month, 4 year
    bool contents = false;      // also search inside files
    uint64_t gen = 0;
    double sentAt = 0;
    bool waiting = false;
    uint64_t total = 0;
    double ms = 0;
    bool fuzzy = false;
    std::string error;
    bool contentDone = true;
    uint64_t contentScanned = 0;
    std::vector<std::string> words;  // for highlighting
    double typedAt = 0;              // debounce
    bool dirty = false;
};

struct Pane {
    std::string path;
    std::vector<std::string> back, forward;
    std::vector<Item> items;       // what is shown (sorted, hidden filtered)
    std::vector<burrow::fs::TrashItem> trash;
    std::string error;
    bool loading = false;
    uint64_t loadGen = 0;
    double shownAt = 0;            // fade-in start
    std::set<std::string> selected;  // by path
    std::string focus;               // path of the keyboard cursor
    std::string anchor;              // shift-range start
    std::unordered_map<std::string, float> scrollMemory;  // folder -> scroll
    float scrollTo = -1;             // pending scroll restore
    bool scrollToFocus = false;
    std::string renaming;            // path being renamed inline
    std::string renameText;
    std::string filter;              // filter bar (Ctrl+I)
    bool filterOpen = false;
    std::string typeAhead;
    double typeAheadAt = 0;
    bool typeAheadPending = false;   // typed while the folder was still loading: jump once it is in
    SearchState search;
    burrow::fs::DiskSpace space;
    std::string watchPath;           // folder the inotify watch follows
    bool needsReload = false;
    std::string selectAfterLoad;     // select this path once the folder reloads (new folder, paste)
    std::vector<std::string> selectManyAfterLoad;
};

struct Tab {
    Pane panes[2];
    bool split = false;
    int active = 0;
    Pane& pane() { return panes[split ? active : 0]; }
};

struct Toast {
    int id = 0;
    std::string text;
    std::string action;          // "Undo", "Show"...
    std::function<void()> onAction;
    double until = 0;
    bool error = false;
    double born = 0;
};

struct UndoStep {
    enum Kind { Move, Copy, Rename, Trash, Create } kind;
    std::vector<std::pair<std::string, std::string>> pairs;  // (from, to)
    std::vector<burrow::fs::TrashItem> trashed;
    std::string label;
};

enum class Layout { Phone, Tablet, Desktop };

struct Dialogs {
    // new folder / new file / rename (single, from a menu on touch) / compress
    bool nameOpen = false;
    std::string nameKind;          // "folder", "file", "compress", "rename"
    std::string nameText, nameError, nameDir, nameTarget;
    int compressFormat = 0;
    // delete forever
    bool deleteOpen = false;
    std::vector<std::string> deleteItems;
    bool emptyTrashOpen = false;
    // properties
    bool propsOpen = false;
    std::vector<std::string> propsPaths;
    std::shared_ptr<std::atomic<bool>> propsCancel;
    std::shared_ptr<burrow::fs::TreeSize> propsSize;
    std::shared_ptr<std::atomic<bool>> propsDone;
    uint32_t propsMode = 0;
    // open with
    bool openWithOpen = false;
    std::vector<std::string> openWithPaths;
    std::vector<burrow::fs::DesktopApp> openWithApps;
    std::string openWithMime;
    int openWithSel = 0;
    bool openWithAlways = false;
    std::string openWithFilter;
    // batch rename
    bool batchOpen = false;
    std::vector<std::string> batchPaths;
    std::string batchFind, batchReplace, batchPattern;
    int batchMode = 0;             // 0 find/replace, 1 pattern "Photo ###"
    int batchStart = 1;
    // settings
    bool settingsOpen = false;
    int settingsTab = 0;
    std::string excludeInput;
    // shortcuts help
    bool helpOpen = false;
    // conflicts are shown from the job itself
};

struct App {
    Settings settings;
    std::vector<Tab> tabs;
    int activeTab = 0;
    burrow::fs::JobRunner jobs;
    std::vector<UndoStep> undo;
    std::vector<Toast> toasts;
    int nextToast = 1;
    std::vector<std::string> clipboard;
    bool clipboardCut = false;
    Searcher searcher;
    Thumbs thumbs;
    Dialogs dlg;
    std::string home;

    std::vector<burrow::fs::Place> places, drives, bookmarks;
    double drivesAt = 0;
    uint64_t trashCount = 0;

    Layout layout = Layout::Desktop;
    float W = 0, H = 0;           // window in px
    bool drawerOpen = false;      // phone: sidebar as a drawer
    bool pathEditing = false;
    std::string pathText;
    bool searchFocusReq = false;
    bool quit = false;
    bool touch = false;
    std::string pendingMenu;      // context menu to open this frame
    std::string menuTarget;       // path the context menu is about ("" = empty space)
    int menuPane = 0;
    double now = 0;
    std::function<void()> wake;   // wake the event loop from another thread
    int inotifyFd = -1;
    std::map<int, std::string> watchByWd;
    std::thread watchThread;
    bool selftest = false;        // drawing for screenshots: no service, no clock-based text
    std::string dragging;         // a drag of the selection is in progress (source pane path)
    std::vector<std::string> dragPaths;
    std::string dropTarget;       // folder under the pointer while dragging
    std::vector<std::string> externalDrops;  // files dropped from another app this frame

    Tab& tab() { return tabs[activeTab]; }
    Pane& pane() { return tab().pane(); }
};

// ---- lifecycle ----
void init(App& a, const std::vector<std::string>& openPaths);
void shutdown(App& a);
void frame(App& a);   // per-frame bookkeeping: loads, searches, jobs, toasts
double nextWake(App& a);

// ---- navigation ----
void navigate(App& a, Pane& p, const std::string& path, bool record = true);
void goBack(App& a, Pane& p);
void goForward(App& a, Pane& p);
void goUp(App& a, Pane& p);
void reload(App& a, Pane& p);
void openItem(App& a, Pane& p, const Item& it, bool newTab = false);
void newTab(App& a, const std::string& path);
void closeTab(App& a, int i);
void toggleSplit(App& a);
std::string displayName(App& a, const std::string& path);

// ---- selection ----
std::vector<std::string> selection(const Pane& p);
std::vector<const Item*> selectedItems(const Pane& p);
const Item* findItem(const Pane& p, const std::string& path);
void selectOnly(Pane& p, const std::string& path);
void selectAll(Pane& p);
void moveFocus(Pane& p, int delta, bool extend, int columns = 1);

// ---- file actions ----
void copySelection(App& a, bool cut);
void paste(App& a, Pane& p);
void trashSelection(App& a, Pane& p);
void deleteSelectionForever(App& a, Pane& p, bool confirmed);
void startRename(App& a, Pane& p);
void commitRename(App& a, Pane& p);
void startNewFolder(App& a, Pane& p, bool file);
void createNamed(App& a);
void duplicateSelection(App& a, Pane& p);
void extractSelection(App& a, Pane& p);
void startCompress(App& a, Pane& p);
void dropOnto(App& a, const std::vector<std::string>& paths, const std::string& folder, bool copy);
void restoreSelection(App& a, Pane& p);
void undoLast(App& a);
void openTerminalHere(App& a, Pane& p);
void openProperties(App& a, const std::vector<std::string>& paths);
void openWithDialog(App& a, const std::vector<std::string>& paths);
void copyPathToClipboard(App& a, Pane& p);
void bookmarkToggle(App& a, const std::string& path);

// ---- search ----
void startSearch(App& a, Pane& p);
void stopSearch(App& a, Pane& p);
void searchChanged(App& a, Pane& p);

// ---- feedback ----
void toast(App& a, const std::string& text, const std::string& action = "", std::function<void()> fn = nullptr,
           bool error = false, double seconds = 5.0);
void refreshPlaces(App& a, bool drivesToo);
void applyView(App& a);   // settings changed (sort, hidden...): re-sort every pane
void sortItems(App& a, std::vector<Item>& v);
ViewMode viewMode(const App& a);

}  // namespace app
