// File actions (copy, paste, trash, rename, new folder, undo...) and the system clipboard.
#include <SDL3/SDL.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstring>

#include "app/state.h"
#include "fs/archive.h"
#include "fs/fmt.h"
#include "fs/launch.h"
#include "fs/mime.h"

namespace app {

namespace fsx = burrow::fs;

namespace {

// ---- system clipboard: file lists other file managers understand ----
std::string gClipUris, gClipGnome, gClipKdeCut, gClipText;
// True while the system clipboard still holds what Burrow put there. Pasting then uses the copy in
// memory instead of asking the display server for our own selection (a round trip through X11/Wayland
// that can stall for a second on slow machines).
bool gClipOwned = false;
const char* kMimes[] = {"text/uri-list", "x-special/gnome-copied-files", "application/x-kde-cutselection",
                        "text/plain;charset=utf-8", "text/plain"};

const void* clipData(void*, const char* mime, size_t* size) {
    const std::string* s = nullptr;
    if (!std::strcmp(mime, "text/uri-list")) s = &gClipUris;
    else if (!std::strcmp(mime, "x-special/gnome-copied-files")) s = &gClipGnome;
    else if (!std::strcmp(mime, "application/x-kde-cutselection")) s = &gClipKdeCut;
    else s = &gClipText;
    *size = s->size();
    return s->data();
}

void publishClipboard(const std::vector<std::string>& paths, bool cut) {
    gClipUris.clear();
    gClipText.clear();
    gClipGnome = cut ? "cut" : "copy";
    for (auto& p : paths) {
        gClipUris += fsx::toFileUri(p) + "\r\n";
        gClipGnome += "\n" + fsx::toFileUri(p);
        gClipText += (gClipText.empty() ? "" : "\n") + p;
    }
    gClipKdeCut = cut ? "1" : "0";
    gClipOwned = SDL_SetClipboardData(clipData, [](void*) { gClipOwned = false; }, nullptr, kMimes, 5);
}

// Files on the system clipboard (copied in Dolphin, Nautilus...). Returns false if none.
bool readClipboard(std::vector<std::string>& paths, bool& cut) {
    paths.clear();
    cut = false;
    size_t n = 0;
    if (SDL_HasClipboardData("x-special/gnome-copied-files")) {
        void* d = SDL_GetClipboardData("x-special/gnome-copied-files", &n);
        std::string s(static_cast<char*>(d), n);
        SDL_free(d);
        size_t nl = s.find('\n');
        cut = s.substr(0, nl) == "cut";
        size_t a = nl == std::string::npos ? s.size() : nl + 1;
        while (a < s.size()) {
            size_t b = s.find('\n', a);
            if (b == std::string::npos) b = s.size();
            std::string p = fsx::fromFileUri(s.substr(a, b - a));
            if (!p.empty()) paths.push_back(p);
            a = b + 1;
        }
    } else if (SDL_HasClipboardData("text/uri-list")) {
        void* d = SDL_GetClipboardData("text/uri-list", &n);
        std::string s(static_cast<char*>(d), n);
        SDL_free(d);
        size_t a = 0;
        while (a < s.size()) {
            size_t b = s.find('\n', a);
            if (b == std::string::npos) b = s.size();
            std::string line = s.substr(a, b - a);
            if (!line.empty() && line[0] != '#') {
                std::string p = fsx::fromFileUri(line);
                if (!p.empty()) paths.push_back(p);
            }
            a = b + 1;
        }
        if (SDL_HasClipboardData("application/x-kde-cutselection")) {
            void* c = SDL_GetClipboardData("application/x-kde-cutselection", &n);
            cut = n > 0 && static_cast<char*>(c)[0] == '1';
            SDL_free(c);
        }
    }
    return !paths.empty();
}

}  // namespace

void copySelection(App& a, bool cut) {
    auto sel = selection(a.pane());
    if (sel.empty()) return;
    if (a.pane().path == kTrashUri) {
        toast(a, "Restore items from the Trash before copying them");
        return;
    }
    a.clipboard = sel;
    a.clipboardCut = cut;
    if (!a.selftest) publishClipboard(sel, cut);
    toast(a, std::string(cut ? "Cut " : "Copied ") + (sel.size() == 1 ? "\"" + fsx::baseName(sel[0]) + "\"" : fsx::plural(sel.size(), "item", "items")));
}

void paste(App& a, Pane& p) {
    if (p.path == kTrashUri || p.search.active) {
        toast(a, "Open a folder to paste into it");
        return;
    }
    std::vector<std::string> paths;
    bool cut = false;
    if (a.selftest || gClipOwned || !readClipboard(paths, cut)) {
        paths = a.clipboard;
        cut = a.clipboardCut;
    }
    if (paths.empty()) {
        toast(a, "Nothing to paste: copy files first");
        return;
    }
    a.jobs.start(cut ? fsx::JobKind::Move : fsx::JobKind::Copy, paths, p.path);
    if (cut) {
        a.clipboard.clear();
        if (!a.selftest) SDL_ClearClipboardData();
    }
}

void trashSelection(App& a, Pane& p) {
    auto sel = selection(p);
    if (sel.empty()) return;
    if (p.path == kTrashUri) {
        deleteSelectionForever(a, p, false);
        return;
    }
    // Keep the cursor near: focus the item after the last trashed one.
    int last = -1;
    for (size_t i = 0; i < p.items.size(); ++i)
        if (p.selected.count(p.items[i].path)) last = int(i);
    for (size_t i = size_t(last + 1); i < p.items.size(); ++i)
        if (!p.selected.count(p.items[i].path)) {
            p.selectAfterLoad = p.items[i].path;
            break;
        }
    a.jobs.start(fsx::JobKind::Trash, sel, "");
}

void deleteSelectionForever(App& a, Pane& p, bool confirmed) {
    auto sel = selection(p);
    if (sel.empty()) return;
    if (!confirmed) {
        a.dlg.deleteOpen = true;
        a.dlg.deleteDirect = false;
        a.dlg.deleteItems = sel;
        return;
    }
    if (p.path == kTrashUri) {
        std::vector<fsx::TrashItem> items;
        for (auto* it : selectedItems(p))
            if (it->trashIndex >= 0) items.push_back(p.trash[size_t(it->trashIndex)]);
        std::string err;
        size_t ok = 0;
        for (auto& t : items) ok += fsx::deleteItem(t, err) ? 1 : 0;
        toast(a, "Deleted " + fsx::plural(ok, "item", "items") + " forever", "", nullptr, !err.empty());
        reload(a, p);
        a.trashCount = fsx::trashCount();
        return;
    }
    a.jobs.start(fsx::JobKind::Delete, sel, "");
}

void restoreSelection(App& a, Pane& p) {
    if (p.path != kTrashUri) return;
    std::vector<fsx::TrashItem> items;
    for (auto* it : selectedItems(p))
        if (it->trashIndex >= 0) items.push_back(p.trash[size_t(it->trashIndex)]);
    if (!items.empty()) a.jobs.startRestore(items);
}

void startRename(App& a, Pane& p) {
    auto sel = selection(p);
    if (sel.empty() || p.path == kTrashUri) return;
    if (sel.size() > 1) {
        a.dlg.batchOpen = true;
        a.dlg.batchPaths = sel;
        a.dlg.batchFind.clear();
        a.dlg.batchReplace.clear();
        a.dlg.batchPattern = "File ###";
        return;
    }
    p.renaming = sel[0];
    p.renameText = fsx::baseName(sel[0]);
    p.focus = sel[0];
    p.scrollToFocus = true;
}

void commitRename(App& a, Pane& p) {
    if (p.renaming.empty()) return;
    std::string from = p.renaming;
    std::string name = p.renameText;
    while (!name.empty() && name.back() == ' ') name.pop_back();
    p.renaming.clear();
    if (name.empty() || name == fsx::baseName(from)) return;
    std::string to = fsx::joinPath(fsx::parentPath(from), name);
    std::string err;
    if (!fsx::renamePath(from, to, err)) {
        toast(a, err, "", nullptr, true);
        return;
    }
    UndoStep u;
    u.kind = UndoStep::Rename;
    u.pairs = {{from, to}};
    u.label = "Renamed to \"" + name + "\"";
    pushUndo(a, u);
    p.selectAfterLoad = to;
    p.selected = {to};
    p.focus = to;
    if (!a.selftest) a.searcher.touch(fsx::parentPath(from));
    if (p.search.active) {
        for (auto& it : p.items)
            if (it.path == from) {
                it.path = to;
                it.name = name;
            }
    } else {
        reload(a, p);
    }
    toast(a, u.label, "Undo", [&a] { undoLast(a); });
}

void startNewFolder(App& a, Pane& p, bool file) {
    if (p.path == kTrashUri || p.search.active) return;
    a.dlg.nameOpen = true;
    a.dlg.nameKind = file ? "file" : "folder";
    a.dlg.nameText = fsx::uniqueName(p.path, file ? "New file.txt" : "New folder");
    a.dlg.nameDir = p.path;
    a.dlg.nameError.clear();
}

void startCompress(App& a, Pane& p) {
    auto sel = selection(p);
    if (sel.empty() || p.path == kTrashUri) return;
    if (fsx::archiveFormats().empty()) {
        toast(a, "Install libarchive (bsdtar), zip or 7zip to make archives", "", nullptr, true);
        return;
    }
    a.dlg.nameOpen = true;
    a.dlg.nameKind = "compress";
    a.dlg.nameText = sel.size() == 1 ? fsx::stemOf(fsx::baseName(sel[0])) : fsx::baseName(p.search.active ? fsx::parentPath(sel[0]) : p.path);
    a.dlg.nameDir = fsx::parentPath(sel[0]);
    a.dlg.nameError.clear();
}

void createNamed(App& a) {
    Dialogs& d = a.dlg;
    std::string name = d.nameText;
    while (!name.empty() && name.back() == ' ') name.pop_back();
    if (name.empty() || name.find('/') != std::string::npos || name == "." || name == "..") {
        d.nameError = "Use a name without \"/\"";
        return;
    }
    Pane& p = a.pane();
    if (d.nameKind == "compress") {
        auto fmts = fsx::archiveFormats();
        std::string ext = fmts[size_t(std::clamp(d.compressFormat, 0, int(fmts.size()) - 1))];
        std::string target = fsx::joinPath(d.nameDir, name + "." + ext);
        if (fsx::exists(target)) {
            d.nameError = "\"" + name + "." + ext + "\" already exists here";
            return;
        }
        a.jobs.start(fsx::JobKind::Compress, selection(p), target);
        d.nameOpen = false;
        return;
    }
    std::string path = fsx::joinPath(d.nameDir, name);
    std::string err;
    bool ok = d.nameKind == "file" ? fsx::makeEmptyFile(path, err) : fsx::makeFolder(path, err);
    if (!ok) {
        d.nameError = err;
        return;
    }
    d.nameOpen = false;
    UndoStep u;
    u.kind = UndoStep::Create;
    u.pairs = {{"", path}};
    u.label = "Created \"" + name + "\"";
    pushUndo(a, u);
    p.selectAfterLoad = path;
    reload(a, p);
    if (!a.selftest) a.searcher.touch(d.nameDir);
}

void duplicateSelection(App& a, Pane& p) {
    auto sel = selection(p);
    if (sel.empty() || p.path == kTrashUri) return;
    // Copy into its own folder: the job names the copies "x (2)".
    std::map<std::string, std::vector<std::string>> byDir;
    for (auto& s : sel) byDir[fsx::parentPath(s)].push_back(s);
    for (auto& [dir, items] : byDir) a.jobs.start(fsx::JobKind::Copy, items, dir);
}

// Links to the items, next to them or in `folder`.
void linkInto(App& a, const std::vector<std::string>& paths, const std::string& folder) {
    if (paths.empty() || folder == kTrashUri) return;
    UndoStep u;
    u.kind = UndoStep::Create;
    std::string err;
    for (auto& s : paths) {
        std::string to = fsx::joinPath(folder, fsx::uniqueName(folder, "Link to " + fsx::baseName(s)));
        if (fsx::makeLink(s, to, err)) u.pairs.push_back({"", to});
    }
    if (!err.empty()) toast(a, err, "", nullptr, true);
    if (u.pairs.empty()) return;
    u.label = "Created " + (u.pairs.size() == 1 ? "\"" + fsx::baseName(u.pairs[0].second) + "\"" : fsx::plural(u.pairs.size(), "link", "links"));
    pushUndo(a, u);
    toast(a, u.label, "Undo", [&a] { undoLast(a); });
    if (!a.selftest) a.searcher.touch(folder);
    for (auto& t : a.tabs)
        for (auto& p : t.panes)
            if (p.path == folder && !p.search.active) {
                p.selectManyAfterLoad.clear();
                for (auto& pr : u.pairs) p.selectManyAfterLoad.push_back(pr.second);
                reload(a, p);
            }
}

void linkSelection(App& a, Pane& p) {
    if (p.path == kTrashUri) return;
    std::map<std::string, std::vector<std::string>> byDir;
    for (auto& s : selection(p)) byDir[fsx::parentPath(s)].push_back(s);
    for (auto& [dir, items] : byDir) linkInto(a, items, dir);
}

// Split view: Shift+F5 / Shift+F6.
void sendToOtherPane(App& a, bool copy) {
    Tab& t = a.tab();
    if (!t.split) {
        toast(a, "Open the split view first (F3)");
        return;
    }
    Pane &from = t.panes[t.active], &to = t.panes[1 - t.active];
    auto sel = selection(from);
    if (sel.empty() || from.path == kTrashUri) return;
    if (to.search.active || (to.path == from.path && !from.search.active)) {
        toast(a, "Show a different folder in the other pane");
        return;
    }
    dropOnto(a, sel, to.path, copy, !copy);
}

void extractSelection(App& a, Pane& p) {
    std::vector<std::string> arcs;
    for (auto* it : selectedItems(p))
        if (!it->dir && fsx::isArchive(it->name)) arcs.push_back(it->path);
    if (arcs.empty()) return;
    a.jobs.start(fsx::JobKind::Extract, arcs, fsx::parentPath(arcs[0]));
}

void dropOnto(App& a, const std::vector<std::string>& paths, const std::string& folder, bool copy, bool forceMove) {
    if (paths.empty() || folder.empty() || folder == kTrashUri) {
        if (folder == kTrashUri && !paths.empty()) a.jobs.start(fsx::JobKind::Trash, paths, "");
        return;
    }
    for (auto& s : paths)
        if (s == folder || fsx::isUnderPath(folder, s)) {
            toast(a, "Can't move a folder into itself", "", nullptr, true);
            return;
        }
    // Different drive -> copy (like every desktop file manager); same drive -> move.
    if (!copy && !forceMove) {
        struct stat a1, b1;
        if (stat(paths[0].c_str(), &a1) == 0 && stat(folder.c_str(), &b1) == 0 && a1.st_dev != b1.st_dev) copy = true;
    }
    a.jobs.start(copy ? fsx::JobKind::Copy : fsx::JobKind::Move, paths, folder);
}

void pushUndo(App& a, UndoStep u) {
    a.undo.push_back(std::move(u));
    if (a.undo.size() > 50) a.undo.erase(a.undo.begin());
    a.redo.clear();
}

void undoLast(App& a) {
    // A job still running isn't on the undo stack yet: undoing now would undo the step before it.
    if (a.jobs.anyActive()) {
        toast(a, "Wait for the current file operation to finish, then undo");
        return;
    }
    if (!a.jobs.jobs().empty()) frame(a);  // a job just finished: record it before undoing
    if (a.undo.empty()) {
        toast(a, "Nothing to undo");
        return;
    }
    UndoStep u = a.undo.back();
    a.undo.pop_back();
    // The step's own "… Undo" toast would now offer to undo something else: close it.
    for (auto& t : a.toasts)
        if (t.action == "Undo" && t.until > a.now) t.until = a.now;
    std::string err;
    size_t done = 0;
    UndoStep back = u;  // what redo needs to do it again
    if (u.kind != UndoStep::Rename && u.kind != UndoStep::Move) back.trashed.clear();
    if (u.kind == UndoStep::Trash) back.pairs.clear();
    switch (u.kind) {
        case UndoStep::Rename:
        case UndoStep::Move:
            for (auto it = u.pairs.rbegin(); it != u.pairs.rend(); ++it) {
                if (it->second.empty()) continue;
                if (fsx::moveTree(it->second, it->first, nullptr, err)) ++done;
            }
            break;
        case UndoStep::Copy:
        case UndoStep::Create:
            // Undoing a copy never destroys data for good: the copies go to the Trash.
            for (auto& pr : u.pairs) {
                fsx::TrashItem ti;
                if (pr.second.empty() || !fsx::trashPath(pr.second, ti, err)) continue;
                ++done;
                back.trashed.push_back(ti);
            }
            break;
        case UndoStep::Trash:
            for (auto& t : u.trashed) {
                std::string to;
                if (!fsx::restoreItem(t, to, err)) continue;
                ++done;
                back.pairs.push_back({to, ""});
            }
            break;
    }
    if (done) a.redo.push_back(back);
    if (!err.empty()) toast(a, "Undo was partial: " + err, "", nullptr, true);
    else toast(a, "Undone: " + u.label);
    for (auto& t : a.tabs)
        for (auto& p : t.panes) {
            if (!p.path.empty()) reload(a, p);
            if (p.usage && done) p.usage->stale = true;  // files came back (or moved) behind the disk usage view's back
        }
    a.trashCount = fsx::trashCount();
}

void redoLast(App& a) {
    if (a.jobs.anyActive()) {
        toast(a, "Wait for the current file operation to finish, then redo");
        return;
    }
    if (!a.jobs.jobs().empty()) frame(a);
    if (a.redo.empty()) {
        toast(a, "Nothing to redo");
        return;
    }
    UndoStep r = a.redo.back();
    a.redo.pop_back();
    UndoStep u = r;
    u.pairs.clear();
    u.trashed.clear();
    std::string err;
    switch (r.kind) {
        case UndoStep::Rename:
        case UndoStep::Move:
            for (auto& pr : r.pairs) {
                if (pr.second.empty()) continue;
                if (fsx::exists(pr.second)) err = "\"" + fsx::baseName(pr.second) + "\" already exists there";  // never overwrite
                else if (fsx::moveTree(pr.first, pr.second, nullptr, err)) u.pairs.push_back(pr);
            }
            break;
        case UndoStep::Copy:
        case UndoStep::Create:
            for (auto& t : r.trashed) {  // undoing put the copies in the Trash
                std::string to;
                if (fsx::restoreItem(t, to, err)) u.pairs.push_back({"", to});
            }
            break;
        case UndoStep::Trash:
            for (auto& pr : r.pairs) {
                fsx::TrashItem ti;
                if (fsx::trashPath(pr.first, ti, err)) u.trashed.push_back(ti);
            }
            break;
    }
    if (!u.pairs.empty() || !u.trashed.empty()) a.undo.push_back(u);
    if (!err.empty()) toast(a, "Redo was partial: " + err, "", nullptr, true);
    else toast(a, "Redone: " + u.label, "Undo", [&a] { undoLast(a); });
    for (auto& t : a.tabs)
        for (auto& p : t.panes) {
            if (!p.path.empty()) reload(a, p);
            if (p.usage) p.usage->stale = true;
        }
    a.trashCount = fsx::trashCount();
}

void openTerminalHere(App& a, Pane& p) {
    std::string dir = p.path == kTrashUri ? a.home : p.path;
    auto sel = selectedItems(p);
    if (sel.size() == 1 && sel[0]->dir && p.search.active) dir = sel[0]->path;
    else if (p.search.active && sel.size() == 1) dir = sel[0]->folder;
    std::string err;
    if (!fsx::openTerminal(dir, err)) toast(a, err, "", nullptr, true);
}

void openProperties(App& a, const std::vector<std::string>& paths) {
    if (paths.empty()) return;
    Dialogs& d = a.dlg;
    if (d.propsCancel) *d.propsCancel = true;
    d.propsOpen = true;
    d.propsPaths = paths;
    d.propsCancel = std::make_shared<std::atomic<bool>>(false);
    d.propsSize = std::make_shared<fsx::TreeSize>();
    d.propsDone = std::make_shared<std::atomic<bool>>(false);
    fsx::FileEntry e;
    d.propsMode = fsx::statEntry(paths[0], e) ? (e.mode & 07777) : 0;
    auto cancel = d.propsCancel;
    auto size = d.propsSize;
    auto done = d.propsDone;
    auto wake = a.wake;
    std::thread([paths, cancel, size, done, wake] {
        fsx::TreeSize total;
        for (auto& p : paths) {
            fsx::TreeSize t = fsx::treeSize(p, *cancel);
            total.bytes += t.bytes;
            total.files += t.files;
            total.folders += t.folders;
        }
        *size = total;
        *done = true;
        if (wake) wake();
    }).detach();
}

void openWithDialog(App& a, const std::vector<std::string>& paths) {
    if (paths.empty()) return;
    Dialogs& d = a.dlg;
    d.openWithOpen = true;
    d.openWithPaths = paths;
    d.openWithMime = fsx::mimeForPath(paths[0], fsx::isDirectory(paths[0]));
    d.openWithApps = fsx::appsForMime(d.openWithMime);
    // Every other app after the suggested ones, for "something else".
    for (auto& app : fsx::allApps()) {
        bool dup = false;
        for (auto& x : d.openWithApps)
            if (x.id == app.id) dup = true;
        if (!dup) d.openWithApps.push_back(app);
    }
    d.openWithSel = 0;
    d.openWithAlways = false;
    d.openWithFilter.clear();
}

void copyPathToClipboard(App& a, Pane& p) {
    auto sel = selection(p);
    std::string s;
    if (sel.empty()) s = p.path;
    for (auto& x : sel) s += (s.empty() ? "" : "\n") + x;
    if (!a.selftest) SDL_SetClipboardText(s.c_str());
    toast(a, sel.size() > 1 ? "Copied " + std::to_string(sel.size()) + " paths" : "Copied the path");
}

void bookmarkToggle(App& a, const std::string& path) {
    std::string err;
    if (fsx::isBookmarked(path)) {
        if (fsx::removeBookmark(path, err)) toast(a, "Removed the bookmark");
        else toast(a, err, "", nullptr, true);
    } else if (fsx::addBookmark(path, err)) {
        toast(a, "Bookmarked " + displayName(a, path));
    }
    refreshPlaces(a, false);
}

}  // namespace app
