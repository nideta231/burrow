// Everything the window shows: tabs, panes (folder or search results), selection, clipboard,
// undo, toasts and dialogs. Drawing lives in shell/fileview/sidebar/preview/dialogs.cpp.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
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
#include "fs/du.h"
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
    int64_t mtime = 0, atime = 0, btime = 0;
    uint32_t mode = 0, uid = 0, gid = 0;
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
    std::string sort;           // column id; "" = best match first
    bool sortDesc = false;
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

// Disk usage view of a folder (WinDirStat style): size tree, file types and a cushion treemap.
// Lives on a Pane and replaces its file list while open (src/app/usage.cpp).
struct UsageView {
    std::string root;
    std::shared_ptr<burrow::fs::DuScan> scan;
    bool oneFs = true;
    uint32_t zoom = 0;                   // the treemap shows this folder
    uint32_t sel = burrow::fs::kNoNode;  // selected in tree and map
    uint32_t hover = burrow::fs::kNoNode;
    uint32_t menuNode = burrow::fs::kNoNode;
    std::vector<uint8_t> open;           // per node: expanded in the tree
    std::vector<uint32_t> rows;          // visible tree rows
    bool rowsDirty = true, scrollToSel = false;
    int type = -1;                       // highlighted file type (index into tree.exts), -1 none
    std::vector<uint32_t> extColor;      // per type: base colour 0xRRGGBB
    // treemap image
    unsigned tex = 0;
    int texW = 0, texH = 0;
    std::vector<burrow::fs::TreemapRect> rects;
    bool mapDirty = true;
    int wantW = 0, wantH = 0;
    double sizeChangedAt = 0;
    float split = 0.55f;                 // tree/map split (fraction of the height)
    int tab = 0;                         // phone: 0 folders, 1 map, 2 types
    bool stale = false;                  // files changed outside the removals we tracked
    double pressAt = 0;                  // touch long press
    bool openMenuReq = false;            // open the context menu for menuNode this frame
    bool prepared = false;
    ~UsageView();
};

struct Pane {
    std::string path;
    std::shared_ptr<UsageView> usage;  // disk usage view open in this pane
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
    std::vector<std::array<float, 3>> headerBoxes;  // drawn header cells: column, x0, x1 (tests)
    float headerY = 0;
    float scrollX = 0;               // details view with more columns than fit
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
    bool deleteDirect = false;     // deleteItems are paths to delete as listed (disk usage view)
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
    // A deque: opening a tab must not move the others. Drawing and actions hold references to a tab's pane
    // (and its path) while they open a new one; with a vector that crashed on Ctrl+T.
    std::deque<Tab> tabs;
    int activeTab = 0;
    burrow::fs::JobRunner jobs;
    std::vector<UndoStep> undo, redo;
    std::vector<std::string> closedTabs;  // Ctrl+Shift+T
    bool keyCursor = false;       // Ctrl+arrows moved the cursor away from the selection: draw it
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
    bool crumbCut = false;        // the address bar had to shorten the current folder name this frame
    std::map<std::string, std::array<float, 4>> rowRects;  // self-test only: drawn row of each path (x0, y0, x1, y1)
    std::string pendingMenu;      // context menu to open this frame
    bool mainMenuReq = false;     // open the toolbar menu this frame (self-test)
    bool popupOpenAtEnd = false;  // a menu/dialog was open when the last frame ended
    std::string menuTarget;       // path the context menu is about ("" = empty space)
    int menuPane = 0;
    bool placeEnter = false;
    int placeCursor = -1;         // Ctrl+P: keyboard cursor in the sidebar, -1 = the files have the keyboard
    std::vector<std::string> placePaths;  // the sidebar rows it walks through
    int columnMenu = -1;          // column whose header menu is open
    double now = 0;
    std::function<void()> wake;   // wake the event loop from another thread
    int inotifyFd = -1;
    std::map<int, std::string> watchByWd;
    std::thread watchThread;
    bool selftest = false;        // drawing for screenshots: no service, no clock-based text
    std::string dragging;         // a drag of the selection is in progress (source pane path)
    std::vector<std::string> dragPaths;
    std::string dropTarget;       // folder under the pointer while dragging (found while drawing this frame)
    std::string dropShown;        // last frame's dropTarget: rows are drawn before this frame's is known
    // Drags that cross the window edge (dnd.cpp). SDL reports them as drop events, not as mouse moves.
    std::vector<std::string> externalDrops;  // files received with the drop
    bool dragExternal = false;    // the files come from another app (dragging = "external:")
    bool dragOffered = false;     // our own drag has been offered to the display server
    bool dragSystem = false;      // Wayland: the compositor runs our drag, even over this window
    bool dragForeign = false;     // X11: our drag is over another app's window
    bool dropHover = false;       // a system drag is over this window, at dropX, dropY
    bool dropReady = false;       // ... and was dropped: handled by finishDrag once the target is known
    float dropX = 0, dropY = 0;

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
void openInTab(App& a, const std::string& path, const std::string& label);  // in the background, with a message
void closeTab(App& a, int i);
void reopenTab(App& a);
void moveTab(App& a, int dir);
void newWindow(App& a, const std::string& path);
void sortSearch(App& a, Pane& p);
void toggleSplit(App& a);
std::string displayName(App& a, const std::string& path);

// ---- selection ----
std::vector<std::string> selection(const Pane& p);
std::vector<const Item*> selectedItems(const Pane& p);
const Item* findItem(const Pane& p, const std::string& path);
void selectOnly(Pane& p, const std::string& path);
void selectAll(Pane& p);
void moveFocus(Pane& p, int delta, bool extend, bool select = true);  // select = false: only the cursor (Ctrl+arrows)
void invertSelection(Pane& p);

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
void dropOnto(App& a, const std::vector<std::string>& paths, const std::string& folder, bool copy, bool forceMove = false);
void linkInto(App& a, const std::vector<std::string>& paths, const std::string& folder);
void linkSelection(App& a, Pane& p);
void sendToOtherPane(App& a, bool copy);
void restoreSelection(App& a, Pane& p);
void undoLast(App& a);
void redoLast(App& a);
void pushUndo(App& a, UndoStep u);  // a new action: whatever was undone before can no longer be redone
void openTerminalHere(App& a, Pane& p);
void openProperties(App& a, const std::vector<std::string>& paths);
void openWithDialog(App& a, const std::vector<std::string>& paths);
void copyPathToClipboard(App& a, Pane& p);
void bookmarkToggle(App& a, const std::string& path);

// ---- disk usage ----
void openUsage(App& a, Pane& p, const std::string& folder);  // scans the folder and shows the usage view
void closeUsage(App& a, Pane& p);
bool usageShortcuts(App& a, Pane& p);  // keys while the usage view is open; true = handled
void usageJobFinished(App& a, const burrow::fs::Job& j);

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
