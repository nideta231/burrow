// Dialogs: new folder/file, compress, delete forever, empty Trash, file conflicts, properties,
// open with, batch rename, settings and the shortcut sheet.
#include <algorithm>
#include <cstring>
#include <ctime>
#include <fstream>

#include "app/ui.h"
#include "fs/archive.h"
#include "fs/fmt.h"
#include "fs/launch.h"
#include "fs/mime.h"
#include "imgui_internal.h"
#include "index/engine.h"
#include "ui/fileicons.h"
#include "ui/widgets.h"

namespace app {

using namespace ui;
namespace fsx = burrow::fs;

namespace {

// Opens the popup the first frame a flag turns on; returns true while it should be drawn.
bool syncOpen(const char* id, bool& flag) {
    if (flag && !ImGui::IsPopupOpen(id)) ImGui::OpenPopup(id);
    return flag;
}

float cursorY() { return ImGui::GetCursorScreenPos().y; }
float cursorX() { return ImGui::GetCursorScreenPos().x; }
float contentW() { return ImGui::GetContentRegionAvail().x; }
void advance(float h) { ImGui::Dummy(ImVec2(contentW(), h)); }

void para(const std::string& s, ImU32 col = 0, float sizeDp = sz::body) {
    ImGui::PushStyleColor(ImGuiCol_Text, col ? col : pal().text2);
    ImGui::PushFont(fontOf(Weight::Regular), D(sizeDp));
    ImGui::PushTextWrapPos(cursorX() + contentW());
    ImGui::TextUnformatted(s.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    ImGui::PopStyleColor();
}

// Two right-aligned buttons; returns 1 for primary, 2 for cancel, 0 for none.
int footer(const char* primary, ButtonKind kind = ButtonKind::Primary, bool enabled = true, const char* cancel = "Cancel") {
    advance(D(6));
    float y = cursorY();
    float x1 = cursorX() + contentW();
    float pw = std::max(D(96), buttonWidth(primary));
    float cw = cancel ? std::max(D(88), buttonWidth(cancel)) : 0;
    int r = 0;
    if (button("primary", x1 - pw, y, pw, primary, kind, Icon::None, enabled)) r = 1;
    if (cancel && button("cancel", x1 - pw - D(8) - cw, y, cw, cancel, ButtonKind::Ghost)) r = 2;
    advance(D(34));
    return r;
}

bool enterPressed() {
    // The Enter (or Alt+Enter) that opened this dialog arrives in the same frame: it must not answer it too.
    if (ImGui::IsWindowAppearing()) return false;
    return ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
}

void nameDialog(App& a) {
    Dialogs& d = a.dlg;
    if (!syncOpen("dlg_name", d.nameOpen)) return;
    const char* title = d.nameKind == "folder" ? "New folder" : d.nameKind == "file" ? "New file" : "Compress";
    Icon ic = d.nameKind == "folder" ? Icon::CreateNewFolder : d.nameKind == "file" ? Icon::NoteAdd : Icon::FolderZip;
    if (!beginDialog("dlg_name", title, 420, &d.nameOpen, ic)) return;
    std::string where = "In " + fsx::tildePath(d.nameDir, a.home);
    para(where, pal().muted, sz::small);
    advance(D(4));
    InputOpts o;
    o.autofocus = true;
    o.selectStem = d.nameKind != "compress";
    o.selectAll = d.nameKind == "compress";
    float y = cursorY();
    InputResult r = textInput("name", cursorX(), y, contentW(), d.nameText, o);
    advance(D(36));
    if (r.changed) d.nameError.clear();
    if (d.nameKind == "compress") {
        auto fmts = fsx::archiveFormats();
        std::vector<std::string> labels;
        for (auto& f : fmts) labels.push_back("." + f);
        if (!labels.empty()) {
            advance(D(4));
            segmented("fmt", cursorX(), cursorY(), labels, {}, d.compressFormat, 0, 30);
            advance(D(32));
        }
    }
    if (!d.nameError.empty()) para(d.nameError, pal().danger, sz::small);
    int f = footer(d.nameKind == "compress" ? "Compress" : "Create");
    if (f == 1 || r.submitted) createNamed(a);
    if (f == 2 || r.cancelled) d.nameOpen = false;
    if (!d.nameOpen) closeCurrentDialog();
    endDialog();
}

void deleteDialog(App& a) {
    Dialogs& d = a.dlg;
    if (!syncOpen("dlg_delete", d.deleteOpen)) return;
    if (!beginDialog("dlg_delete", "Delete forever?", 440, &d.deleteOpen, Icon::DeleteForever)) return;
    std::string what = d.deleteItems.size() == 1 ? "\"" + fsx::baseName(d.deleteItems[0]) + "\"" : fsx::plural(d.deleteItems.size(), "item", "items");
    para(what + " will be deleted right away. This can't be undone.");
    if (a.pane().path != kTrashUri || d.deleteDirect) para("Tip: Delete moves things to the Trash instead, where you can get them back.", pal().muted, sz::small);
    int f = footer("Delete forever", ButtonKind::Danger);
    if (f == 1 || enterPressed()) {
        if (d.deleteDirect) a.jobs.start(fsx::JobKind::Delete, d.deleteItems, "");
        else deleteSelectionForever(a, a.pane(), true);
        d.deleteOpen = false;
    }
    if (f == 2) d.deleteOpen = false;
    if (!d.deleteOpen) {
        d.deleteDirect = false;
        closeCurrentDialog();
    }
    endDialog();
}

void emptyTrashDialog(App& a) {
    Dialogs& d = a.dlg;
    if (!syncOpen("dlg_empty", d.emptyTrashOpen)) return;
    if (!beginDialog("dlg_empty", "Empty the Trash?", 420, &d.emptyTrashOpen, Icon::DeleteForever)) return;
    para(fsx::plural(a.trashCount, "item", "items") + " will be deleted forever.");
    int f = footer("Empty Trash", ButtonKind::Danger);
    if (f == 1 || enterPressed()) {
        std::string err;
        if (fsx::emptyTrash(err)) toast(a, "The Trash is empty");
        else toast(a, err, "", nullptr, true);
        a.trashCount = fsx::trashCount();
        for (auto& t : a.tabs)
            for (auto& p : t.panes)
                if (p.path == kTrashUri) reload(a, p);
        d.emptyTrashOpen = false;
    }
    if (f == 2) d.emptyTrashOpen = false;
    if (!d.emptyTrashOpen) closeCurrentDialog();
    endDialog();
}

void conflictDialog(App& a) {
    std::shared_ptr<fsx::Job> job;
    for (auto& j : a.jobs.jobs())
        if (j->state == fsx::JobState::AskConflict) {
            job = j;
            break;
        }
    static bool open = false;
    if (!job) {
        open = false;
        return;
    }
    open = true;
    if (!syncOpen("dlg_conflict", open)) return;
    if (!beginDialog("dlg_conflict", "Already exists", 500, &open, Icon::Difference)) {
        if (!open) job->answerConflict(fsx::Resolution::Cancel, false);
        return;
    }
    fsx::Conflict c;
    {
        std::lock_guard<std::mutex> lk(job->mu);
        c = job->conflict;
    }
    para("\"" + fsx::baseName(c.target) + "\" is already in " + fsx::tildePath(fsx::parentPath(c.target), a.home) + ".");
    advance(D(6));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& p = pal();
    int64_t now = std::time(nullptr);
    auto card = [&](const char* label, bool dir, uint64_t size, int64_t t, const std::string& path, bool newer) {
        float x = cursorX(), y = cursorY(), w = contentW();
        rect(dl, x, y, x + w, y + D(56), p.surface2, 10);
        drawFileIcon(dl, x + D(28), y + D(28), D(32), fsx::kindFor(path, dir), fsx::extensionOf(path));
        text(dl, x + D(56), y + D(9), p.text, label, Weight::Semi, sz::small);
        std::string meta = (dir ? std::string("Folder") : fsx::formatBytes(size)) + "  ·  " + fsx::formatDate(t, now) + (newer ? "  ·  newer" : "");
        textFit(dl, x + D(56), y + D(29), w - D(66), newer ? p.accentText : p.muted, meta, Weight::Regular, sz::small);
        advance(D(60));
    };
    card("Already there", c.targetIsDir, c.targetSize, c.targetTime, c.target, c.targetTime > c.sourceTime);
    card("Incoming", c.sourceIsDir, c.sourceSize, c.sourceTime, c.source, c.sourceTime > c.targetTime);
    static bool all = false;
    advance(D(2));
    checkbox("all", cursorX(), cursorY(), all, "Do this for every clash in this job");
    advance(D(24));
    float y = cursorY(), x1 = cursorX() + contentW();
    float bw = (contentW() - D(16)) / 3;
    fsx::Resolution r = fsx::Resolution::None;
    if (button("skip", cursorX(), y, bw, "Skip", ButtonKind::Secondary)) r = fsx::Resolution::Skip;
    if (button("both", cursorX() + bw + D(8), y, bw, "Keep both", ButtonKind::Secondary)) r = fsx::Resolution::KeepBoth;
    if (button("replace", x1 - bw, y, bw, c.targetIsDir && c.sourceIsDir ? "Merge" : "Replace", ButtonKind::Primary)) r = fsx::Resolution::Replace;
    advance(D(36));
    if (!open) r = fsx::Resolution::Cancel;
    if (r != fsx::Resolution::None) {
        job->answerConflict(r, all);
        all = false;
        closeCurrentDialog();
    }
    endDialog();
}

void propertiesDialog(App& a) {
    Dialogs& d = a.dlg;
    if (!syncOpen("dlg_props", d.propsOpen)) return;
    if (!beginDialog("dlg_props", "Properties", 460, &d.propsOpen, Icon::Info)) {
        if (d.propsCancel) *d.propsCancel = true;
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& p = pal();
    bool one = d.propsPaths.size() == 1;
    fsx::FileEntry e;
    bool ok = one && fsx::statEntry(d.propsPaths[0], e);
    float x = cursorX(), y = cursorY(), w = contentW();
    if (one) {
        drawFileIcon(dl, x + D(26), y + D(26), D(48), fsx::kindFor(d.propsPaths[0], ok && e.dir), fsx::extensionOf(d.propsPaths[0]));
        textFit(dl, x + D(64), y + D(6), w - D(64), p.text, fsx::baseName(d.propsPaths[0]).empty() ? "/" : fsx::baseName(d.propsPaths[0]), Weight::Semi, sz::title);
        std::string mime = ok ? fsx::mimeForPath(d.propsPaths[0], e.dir) : "";
        textFit(dl, x + D(64), y + D(30), w - D(64), p.muted, ok ? fsx::mimeDescription(mime) : "Can't read it", Weight::Regular, sz::small);
    } else {
        drawFileIcon(dl, x + D(26), y + D(26), D(48), fsx::FileKind::Folder, "");
        text(dl, x + D(64), y + D(14), p.text, fsx::plural(d.propsPaths.size(), "item", "items"), Weight::Semi, sz::title);
    }
    advance(D(60));
    auto row = [&](const char* k, const std::string& v) {
        float ry = cursorY();
        text(dl, cursorX(), ry, p.muted, k, Weight::Regular, sz::small);
        textFit(dl, cursorX() + D(110), ry, contentW() - D(110), p.text, v, Weight::Regular, sz::small, true);
        advance(D(16));
    };
    bool done = d.propsDone && *d.propsDone;
    fsx::TreeSize ts = d.propsSize ? *d.propsSize : fsx::TreeSize();
    std::string sizeS = done ? fsx::formatBytes(ts.bytes) + " (" + fsx::formatCount(ts.bytes) + " bytes)" : "Counting…";
    if (!done) keepAnimating(nowSec() + 0.2);
    row("Size", sizeS);
    if (done && (ts.folders > 0 || ts.files > 1)) row("Contains", fsx::plural(ts.files, "file", "files") + ", " + fsx::plural(ts.folders > 0 && one && ok && e.dir ? ts.folders - 1 : ts.folders, "folder", "folders"));
    row("Location", fsx::tildePath(fsx::parentPath(d.propsPaths[0]), a.home));
    if (ok) {
        row("Modified", fsx::formatDateLong(e.mtime));
        if (e.link) row("Link", "symbolic link");
        // Permissions as three toggles rows (owner / group / others).
        advance(D(6));
        hline(dl, cursorX(), cursorX() + contentW(), cursorY(), p.borderSoft);
        advance(D(8));
        text(dl, cursorX(), cursorY(), p.text2, "Permissions", Weight::Semi, sz::small);
        advance(D(18));
        const char* who[] = {"Owner", "Group", "Others"};
        const char* what[] = {"Read", "Write", "Run"};
        uint32_t mode = d.propsMode;
        bool changed = false;
        for (int i = 0; i < 3; ++i) {
            float ry = cursorY();
            text(dl, cursorX(), ry + D(2), p.muted, who[i], Weight::Regular, sz::small);
            for (int j = 0; j < 3; ++j) {
                uint32_t bit = 1u << (8 - (i * 3 + j));
                bool v = mode & bit;
                ImGui::PushID(i * 3 + j);
                if (checkbox("perm", cursorX() + D(110) + j * D(90), ry, v, what[j])) {
                    mode = v ? (mode | bit) : (mode & ~bit);
                    changed = true;
                }
                ImGui::PopID();
            }
            advance(D(18));
        }
        if (changed && one) {
            std::string err;
            if (fsx::setMode(d.propsPaths[0], mode, err)) d.propsMode = mode;
            else toast(a, err, "", nullptr, true);
        }
    }
    if (footer("Close", ButtonKind::Secondary, true, nullptr) == 1 || enterPressed()) {
        d.propsOpen = false;
        if (d.propsCancel) *d.propsCancel = true;
        closeCurrentDialog();
    }
    endDialog();
}

void openWithDialogDraw(App& a) {
    Dialogs& d = a.dlg;
    if (!syncOpen("dlg_openwith", d.openWithOpen)) return;
    if (!beginDialog("dlg_openwith", "Open with", 460, &d.openWithOpen, Icon::OpenWith)) return;
    const Palette& p = pal();
    para(d.openWithPaths.size() == 1 ? "\"" + fsx::baseName(d.openWithPaths[0]) + "\"  ·  " + fsx::mimeDescription(d.openWithMime)
                                     : fsx::plural(d.openWithPaths.size(), "file", "files"),
         p.muted, sz::small);
    advance(D(2));
    InputOpts o;
    o.leading = Icon::Search;
    o.hint = "Find an app";
    o.autofocus = true;
    o.enterSubmits = true;
    InputResult fr = textInput("filter", cursorX(), cursorY(), contentW(), d.openWithFilter, o);
    advance(D(36));
    std::vector<int> shown;
    std::string f = d.openWithFilter;
    for (char& c : f) c = char(std::tolower((unsigned char)c));
    for (size_t i = 0; i < d.openWithApps.size(); ++i) {
        std::string n = d.openWithApps[i].name;
        for (char& c : n) c = char(std::tolower((unsigned char)c));
        if (f.empty() || n.find(f) != std::string::npos) shown.push_back(int(i));
    }
    if (fr.changed) d.openWithSel = 0;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) d.openWithSel = std::min(d.openWithSel + 1, int(shown.size()) - 1);
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) d.openWithSel = std::max(d.openWithSel - 1, 0);
    float listH = std::min(D(300), float(std::max<size_t>(shown.size(), 1)) * D(38) + D(4));
    ImGui::BeginChild("apps", ImVec2(contentW(), listH));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    bool openNow = false;
    for (size_t k = 0; k < shown.size(); ++k) {
        const fsx::DesktopApp& app = d.openWithApps[size_t(shown[k])];
        float x = cursorX(), y = cursorY(), w = contentW();
        ImGui::PushID(int(k));
        if (ImGui::InvisibleButton("app", ImVec2(w, D(36)))) d.openWithSel = int(k);
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) openNow = true;
        bool sel = int(k) == d.openWithSel;
        if (sel) rect(dl, x, y, x + w, y + D(36), p.selected, 8);
        else if (ImGui::IsItemHovered()) rect(dl, x, y, x + w, y + D(36), p.hover, 8);
        icon(dl, app.terminal ? Icon::Terminal : Icon::Apps, x + D(18), y + D(18), 18, sel ? p.accentText : p.muted);
        textMid(dl, x + D(38), y, y + D(36), p.text, app.name, sel ? Weight::Semi : Weight::Regular, sz::body, w - D(120));
        if (k == 0 && f.empty()) textMid(dl, x + w - D(72), y, y + D(36), p.muted, "Suggested", Weight::Regular, sz::caption);
        if (sel && ImGui::IsKeyPressed(ImGuiKey_DownArrow)) ImGui::SetScrollHereY(0.5f);
        ImGui::PopID();
    }
    if (shown.empty()) para("No app matches.", p.muted);
    ImGui::EndChild();
    advance(D(4));
    checkbox("always", cursorX(), cursorY(), d.openWithAlways, "Always use it for this type");
    advance(D(24));
    int fb = footer("Open", ButtonKind::Primary, !shown.empty());
    if ((fb == 1 || fr.submitted || openNow) && !shown.empty()) {
        const fsx::DesktopApp& app = d.openWithApps[size_t(shown[size_t(std::clamp(d.openWithSel, 0, int(shown.size()) - 1))])];
        std::string err;
        if (d.openWithAlways && !fsx::setDefaultApp(d.openWithMime, app.id, err)) toast(a, err, "", nullptr, true);
        if (!fsx::openWith(app, d.openWithPaths, err)) toast(a, err, "", nullptr, true);
        d.openWithOpen = false;
    }
    if (fb == 2) d.openWithOpen = false;
    if (!d.openWithOpen) closeCurrentDialog();
    endDialog();
}

std::string batchName(const Dialogs& d, const std::string& name, size_t index) {
    if (d.batchMode == 0) {
        if (d.batchFind.empty()) return name;
        std::string out = name;
        size_t pos = 0;
        while ((pos = out.find(d.batchFind, pos)) != std::string::npos) {
            out.replace(pos, d.batchFind.size(), d.batchReplace);
            pos += d.batchReplace.size();
        }
        return out;
    }
    // Pattern: "Photo ###" -> "Photo 001.jpg" (keeps each file's extension).
    std::string pat = d.batchPattern.empty() ? "File ###" : d.batchPattern;
    size_t h = pat.find('#');
    size_t n = 0;
    while (h != std::string::npos && h + n < pat.size() && pat[h + n] == '#') ++n;
    std::string num = std::to_string(size_t(d.batchStart) + index);
    if (n > num.size()) num = std::string(n - num.size(), '0') + num;
    std::string base = h == std::string::npos ? pat + " " + num : pat.substr(0, h) + num + pat.substr(h + n);
    std::string ext = fsx::isDirectory(name) ? "" : fsx::extensionOf(name);
    size_t dot = name.rfind('.');
    if (dot != std::string::npos && dot > 0) return base + name.substr(dot);
    return ext.empty() ? base : base + "." + ext;
}

void batchDialog(App& a) {
    Dialogs& d = a.dlg;
    if (!syncOpen("dlg_batch", d.batchOpen)) return;
    if (!beginDialog("dlg_batch", ("Rename " + std::to_string(d.batchPaths.size()) + " items").c_str(), 520, &d.batchOpen, Icon::DriveFileRenameOutline)) return;
    const Palette& p = pal();
    segmented("mode", cursorX(), cursorY(), {"Find and replace", "Number them"}, {}, d.batchMode, 0, 30);
    advance(D(36));
    InputResult r1, r2;
    if (d.batchMode == 0) {
        InputOpts o;
        o.hint = "Find";
        o.autofocus = true;
        r1 = textInput("find", cursorX(), cursorY(), contentW(), d.batchFind, o);
        if (r1.submitted) focusInput("replace");
        advance(D(38));
        InputOpts o2;
        o2.hint = "Replace with";
        r2 = textInput("replace", cursorX(), cursorY(), contentW(), d.batchReplace, o2);
        advance(D(38));
    } else {
        InputOpts o;
        o.hint = "Name pattern, # = number";
        o.autofocus = true;
        r2 = textInput("pattern", cursorX(), cursorY(), contentW(), d.batchPattern, o);
        advance(D(38));
        para("Each # becomes a digit: \"Trip ###\" gives Trip 001.jpg, Trip 002.jpg… Extensions stay.", p.muted, sz::small);
    }
    // Live preview of the first names.
    ImDrawList* dl = ImGui::GetWindowDrawList();
    advance(D(4));
    std::vector<std::string> names;
    for (auto& s : d.batchPaths) names.push_back(fsx::baseName(s));
    std::vector<size_t> order(names.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t x, size_t y) { return fsx::naturalCompare(names[x], names[y]) < 0; });
    size_t changes = 0;
    bool clash = false;
    std::set<std::string> seen;
    std::vector<std::pair<std::string, std::string>> plan;
    for (size_t k = 0; k < order.size(); ++k) {
        std::string from = names[order[k]], to = batchName(d, from, k);
        if (to != from) ++changes;
        if (!seen.insert(to).second || to.empty() || to.find('/') != std::string::npos) clash = true;
        plan.push_back({d.batchPaths[order[k]], to});
    }
    size_t showN = std::min<size_t>(plan.size(), 6);
    float bh = float(showN) * D(22) + D(14);
    float x = cursorX(), y = cursorY(), w = contentW();
    rect(dl, x, y, x + w, y + bh, p.surface2, 8);
    for (size_t k = 0; k < showN; ++k) {
        float ry = y + D(7) + k * D(22);
        std::string from = fsx::baseName(plan[k].first);
        textFit(dl, x + D(10), ry, w * 0.45f - D(14), p.muted, from, Weight::Regular, sz::small, true);
        icon(dl, Icon::ChevronRight, x + w * 0.47f, ry + D(8), 14, p.faint);
        textFit(dl, x + w * 0.52f, ry, w * 0.48f - D(10), from == plan[k].second ? p.muted : p.text, plan[k].second, Weight::Regular, sz::small, true);
    }
    advance(bh + D(4));
    if (plan.size() > showN) para("and " + std::to_string(plan.size() - showN) + " more", p.muted, sz::caption);
    if (clash) para("Two items would get the same name.", p.danger, sz::small);
    int f = footer(("Rename " + std::to_string(changes)).c_str(), ButtonKind::Primary, changes > 0 && !clash);
    if ((f == 1 || (r2.submitted && changes > 0 && !clash))) {
        UndoStep u;
        u.kind = UndoStep::Rename;
        std::string err;
        size_t ok = 0;
        for (auto& [from, toName] : plan) {
            std::string to = fsx::joinPath(fsx::parentPath(from), toName);
            if (to == from) continue;
            if (fsx::renamePath(from, to, err)) {
                u.pairs.push_back({from, to});
                ++ok;
            }
        }
        u.label = "Renamed " + fsx::plural(ok, "item", "items");
        if (ok) {
            pushUndo(a, u);
            toast(a, u.label, "Undo", [&a] { undoLast(a); });
        }
        if (!err.empty()) toast(a, err, "", nullptr, true);
        std::vector<std::string> sel;
        for (auto& pr : u.pairs) sel.push_back(pr.second);
        a.pane().selectManyAfterLoad = sel;
        reload(a, a.pane());
        if (!a.selftest && !u.pairs.empty()) a.searcher.touch(fsx::parentPath(u.pairs[0].first));
        d.batchOpen = false;
    }
    if (f == 2) d.batchOpen = false;
    if (!d.batchOpen) closeCurrentDialog();
    endDialog();
}

// Index settings live in index.conf (shared with the daemon); reading/writing only the keys we own.
struct IndexConf {
    std::vector<std::string> roots, excludes;
    bool system = false, smart = true;
};
IndexConf readIndexConf() {
    IndexConf c;
    burrow::EngineConfig e = burrow::loadEngineConfig();
    c.roots = e.roots;
    c.excludes = e.excludes;
    c.system = e.includeSystem;
    c.smart = e.smartExcludes;
    return c;
}
void writeIndexConf(const IndexConf& c) {
    std::string path = burrow::configDir() + "/index.conf";
    std::ofstream o(path);
    o << "# Burrow index settings. One entry per line; the index service re-reads this on rebuild.\n";
    for (auto& r : c.roots) o << "root = " << r << "\n";
    for (auto& x : c.excludes) o << "exclude = " << x << "\n";
    o << "system = " << (c.system ? "true" : "false") << "\n";
    o << "smart_excludes = " << (c.smart ? "true" : "false") << "\n";
}

std::vector<SettingsRowLog>* gSettingsRowLog = nullptr;

void settingsDialog(App& a) {
    Dialogs& d = a.dlg;
    if (!syncOpen("dlg_settings", d.settingsOpen)) return;
    if (!beginDialog("dlg_settings", "Settings", 560, &d.settingsOpen, Icon::Settings)) {
        a.settings.save();
        return;
    }
    const Palette& p = pal();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    Settings& s = a.settings;
    segmented("tabs", cursorX(), cursorY(), {"Appearance", "Behaviour", "Search index"}, {Icon::Palette, Icon::Tune, Icon::ManageSearch},
              d.settingsTab, 0, 32);
    advance(D(42));
    // One settings row: title + optional description on the left, a control `ctrlWDp` wide on the right.
    // Descriptions wrap (never "…"). When the text would be squeezed next to a wide control (phones),
    // the control moves under the text instead.
    struct Row {
        float y = 0, textBottom = 0, textRight = 0, ctrlX = 0, ctrlY = 0;
        bool stacked = false;
        std::string title;
    };
    auto beginRow = [&](const char* t, const char* sub, float ctrlWDp, float ctrlOffDp) {
        Row r;
        r.title = t;
        r.y = cursorY();
        float x = cursorX(), cw = D(ctrlWDp);
        float avail = contentW() - (ctrlWDp > 0 ? cw + D(12) : 0);
        float titleW = textWidth(t, Weight::Regular, sz::body);
        r.stacked = ctrlWDp > 0 && (avail < titleW + D(8) || (sub && wrapLines(sub, avail, Weight::Regular, sz::small).size() > 2));
        if (r.stacked) avail = contentW();
        text(dl, x, r.y + D(2), p.text, t, Weight::Regular, sz::body);
        r.textRight = x + titleW;
        r.textBottom = r.y + D(2) + lineHeight(sz::body);
        if (sub) {
            auto lines = wrapLines(sub, avail, Weight::Regular, sz::small);
            textWrap(dl, x, r.y + D(21), avail, p.muted, sub, Weight::Regular, sz::small);
            for (auto& l : lines) r.textRight = std::max(r.textRight, x + textWidth(l, Weight::Regular, sz::small));
            r.textBottom = r.y + D(21) + float(lines.size()) * lineHeight(sz::small);
        }
        r.ctrlX = r.stacked ? x : x + contentW() - cw;
        r.ctrlY = r.stacked ? r.textBottom + D(6) : r.y + D(ctrlOffDp);
        return r;
    };
    // Moves below the row: at least `baseDp` (the one-line height), more for wrapped or stacked rows.
    auto endRow = [&](const Row& r, float baseDp, float ctrlWDp, float ctrlHDp) {
        float bottom = std::max({r.y + D(baseDp), r.textBottom + D(7), r.ctrlY + D(ctrlHDp) + D(r.stacked ? 12 : 0)});
        if (gSettingsRowLog)
            gSettingsRowLog->push_back({r.title, r.textRight, r.textBottom, r.ctrlX, r.ctrlY, r.ctrlX + D(ctrlWDp), r.ctrlY + D(ctrlHDp),
                                        r.y, bottom});
        advance(bottom - r.y);
    };
    auto toggleRow = [&](const char* id, const char* t, const char* sub, bool& v) {
        Row r = beginRow(t, sub, 40, sub ? 8 : 0);
        bool ch = toggle(id, r.ctrlX, r.ctrlY, v);
        // The whole row is the switch's touch area (the 38x22 switch alone is too small to hit).
        ImVec2 keep = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(keep.x, r.y - D(4)));
        ImGui::PushID(id);
        if (ImGui::InvisibleButton("##row", ImVec2(r.ctrlX - keep.x - D(4), std::max(r.textBottom - r.y + D(8), D(40))))) {
            v = !v;
            ch = true;
        }
        handCursor();
        ImGui::PopID();
        ImGui::SetCursorScreenPos(keep);
        endRow(r, sub ? 44 : 30, 40, 22);
        return ch;
    };
    bool themeChanged = false;
    if (d.settingsTab == 0) {
        Row r = beginRow("Theme", nullptr, 246, -4);
        int mode = s.theme == "dark" ? 1 : s.theme == "light" ? 2 : 0;
        if (segmented("theme", r.ctrlX, r.ctrlY, {"System", "Dark", "Light"}, {}, mode, 80, 30)) {
            s.theme = mode == 1 ? "dark" : mode == 2 ? "light" : "system";
            themeChanged = true;
        }
        endRow(r, 40, 246, 30);
        float accW = float(accents().size()) * D(32);
        r = beginRow("Accent colour", nullptr, accW / gS, -4);
        float y = r.ctrlY + D(4);
        float ax = r.ctrlX;
        ImVec2 keepAcc = ImGui::GetCursorScreenPos();  // the swatch buttons move the layout cursor
        for (size_t i = 0; i < accents().size(); ++i) {
            const Accent& ac = accents()[i];
            float cx = ax + i * D(32) + D(14), cy = y + D(10);
            ImGui::SetCursorScreenPos(ImVec2(cx - D(13), cy - D(13)));
            ImGui::PushID(int(i));
            if (ImGui::InvisibleButton("acc", ImVec2(D(26), D(26)))) {
                s.accent = ac.id;
                themeChanged = true;
            }
            handCursor();
            tooltip(ac.label);
            ImGui::PopID();
            dl->AddCircleFilled(ImVec2(cx, cy), D(11), ac.color, 24);
            if (s.accent == ac.id) dl->AddCircle(ImVec2(cx, cy), D(14), p.text, 24, D(2));
        }
        ImGui::SetCursorScreenPos(keepAcc);
        endRow(r, 34, accW / gS, 28);
        r = beginRow("Text size", "Also Ctrl+Plus / Ctrl+Minus for icon size", 246, 2);
        int ts = s.textScale < 0.95f ? 0 : s.textScale > 1.05f ? 2 : 1;
        if (segmented("textsize", r.ctrlX, r.ctrlY, {"Small", "Default", "Large"}, {}, ts, 80, 30)) {
            s.textScale = ts == 0 ? 0.9f : ts == 2 ? 1.15f : 1.0f;
            themeChanged = true;
        }
        endRow(r, 46, 246, 30);
        toggleRow("thumbs", "Thumbnails", "Pictures, videos and PDFs (shared with other file managers)", s.thumbnails);
        if (toggleRow("hidden", "Show hidden files", "Files and folders that start with a dot", s.showHidden)) applyView(a);
    } else if (d.settingsTab == 1) {
        toggleRow("single", "Open with one click", "Otherwise double-click opens, one click selects", s.singleClick);
        if (toggleRow("ff", "Folders before files", nullptr, s.foldersFirst)) applyView(a);
        toggleRow("restore", "Reopen my tabs", "Start where you left off", s.restoreTabs);
        toggleRow("shh", "Hide dot-files in search", "Type hidden:yes or start with a dot to include them", s.searchHideHidden);
        std::string term = fsx::terminalName();
        float tw = textWidth(term.empty() ? "none found" : term, Weight::Semi, sz::small);
        Row r = beginRow("Terminal", "Used by \"Open terminal here\" (F4); set $TERMINAL to change it", tw / gS, 4);
        text(dl, r.ctrlX, r.ctrlY, term.empty() ? p.danger : p.text2, term.empty() ? "none found" : term, Weight::Semi, sz::small);
        endRow(r, 46, tw / gS, 16);
    } else {
        static IndexConf conf;
        static bool loaded = false;
        static bool dirty = false;
        if (!loaded || ImGui::IsWindowAppearing()) {
            conf = readIndexConf();
            loaded = true;
            dirty = false;
        }
        burrow::EngineStatus st = a.selftest ? burrow::EngineStatus{985530, 912004, 73526, 46400000} : a.searcher.status();
        float x = cursorX(), y = cursorY(), w = contentW();
        rect(dl, x, y, x + w, y + D(64), p.surface2, 10);
        auto stat = [&](float cx, const std::string& v, const char* k) {
            text(dl, cx, y + D(12), p.text, v, Weight::Semi, sz::title);
            text(dl, cx, y + D(36), p.muted, k, Weight::Regular, sz::small);
        };
        stat(x + D(16), fsx::formatCount(st.entries), "items");
        stat(x + w * 0.36f, fsx::formatBytes(st.memoryBytes), "in memory");
        stat(x + w * 0.66f, st.scanning ? "Scanning" : (a.searcher.serviceUp() || a.selftest ? "Up to date" : "Offline"), "state");
        advance(D(74));
        text(dl, cursorX(), cursorY(), p.text2, "Folders to index", Weight::Semi, sz::small);
        advance(D(18));
        para(conf.roots.empty() ? "Your home folder and every mounted data drive (default)." : "", p.muted, sz::small);
        for (size_t i = 0; i < conf.roots.size(); ++i) {
            float ry = cursorY();
            icon(dl, Icon::Folder, cursorX() + D(10), ry + D(14), 18, p.muted);
            textMid(dl, cursorX() + D(28), ry, ry + D(28), p.text, fsx::tildePath(conf.roots[i], a.home), Weight::Regular, sz::body, contentW() - D(70));
            ImGui::PushID(int(i));
            if (iconButton("rm", cursorX() + contentW() - D(28), ry, Icon::Close, "Stop indexing this", false, true, 28, 16)) {
                conf.roots.erase(conf.roots.begin() + long(i));
                dirty = true;
                ImGui::PopID();
                break;
            }
            ImGui::PopID();
            advance(D(28));
        }
        advance(D(6));
        text(dl, cursorX(), cursorY(), p.text2, "Never index", Weight::Semi, sz::small);
        advance(D(18));
        if (conf.excludes.empty()) para("Nothing yet. Add a folder below to keep it out of search.", p.muted, sz::small);
        for (size_t i = 0; i < conf.excludes.size(); ++i) {
            float ry = cursorY();
            icon(dl, Icon::VisibilityOff, cursorX() + D(10), ry + D(14), 18, p.muted);
            textMid(dl, cursorX() + D(28), ry, ry + D(28), p.text, fsx::tildePath(conf.excludes[i], a.home), Weight::Regular, sz::body, contentW() - D(70));
            ImGui::PushID(int(i) + 500);
            if (iconButton("rm", cursorX() + contentW() - D(28), ry, Icon::Close, "Index it again", false, true, 28, 16)) {
                conf.excludes.erase(conf.excludes.begin() + long(i));
                dirty = true;
                ImGui::PopID();
                break;
            }
            ImGui::PopID();
            advance(D(28));
        }
        InputOpts o;
        o.hint = "Add a folder path (e.g. ~/Games)";
        o.leading = Icon::Add;
        float iy = cursorY();
        bool stack = contentW() < D(440);  // phone: buttons go under the field so the path stays readable
        float fieldW = stack ? contentW() : contentW() - D(196);
        InputResult r = textInput("addpath", cursorX(), iy, fieldW, d.excludeInput, o);
        float by2 = stack ? iy + D(42) : iy;
        float bw2 = stack ? (contentW() - D(8)) * 0.5f : D(90);
        float bx2 = stack ? cursorX() : cursorX() + contentW() - D(188);
        bool addRoot = button("addroot", bx2, by2, bw2, "Index it", ButtonKind::Secondary, Icon::None, !d.excludeInput.empty());
        bool addEx = button("addex", stack ? bx2 + bw2 + D(8) : cursorX() + contentW() - D(92), by2, stack ? bw2 : D(92), "Skip it",
                            ButtonKind::Secondary, Icon::None, !d.excludeInput.empty());
        advance(stack ? D(82) : D(40));
        if ((addRoot || addEx || r.submitted) && !d.excludeInput.empty()) {
            std::string pth = fsx::normalizePath(d.excludeInput, a.home);
            if (!fsx::isDirectory(pth)) toast(a, "No folder at " + pth, "", nullptr, true);
            else {
                (addRoot ? conf.roots : conf.excludes).push_back(pth);
                d.excludeInput.clear();
                dirty = true;
            }
        }
        if (toggleRow("smart", "Skip build and cache folders", "node_modules, .git, caches, Wine system files (keeps the index small)", conf.smart)) dirty = true;
        if (toggleRow("system", "Include system files", "/usr, /etc, /opt: about 700k more items", conf.system)) dirty = true;
        float by = cursorY();
        if (button("rebuild", cursorX(), by, D(170), dirty ? "Save and rebuild" : "Rebuild index", dirty ? ButtonKind::Primary : ButtonKind::Secondary, Icon::Sync)) {
            if (dirty) writeIndexConf(conf);
            dirty = false;
            if (!a.selftest) a.searcher.rebuild();
            toast(a, "Rebuilding the index in the background");
        }
        advance(D(40));
    }
    if (themeChanged) {
        setTheme(s.theme, s.accent);
        s.save();
    }
    endDialog();
    if (!d.settingsOpen) s.save();
}

void helpDialog(App& a) {
    Dialogs& d = a.dlg;
    if (!syncOpen("dlg_help", d.helpOpen)) return;
    if (!beginDialog("dlg_help", "Keyboard shortcuts", 720, &d.helpOpen, Icon::Keyboard)) return;
    const Palette& p = pal();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    struct K {
        const char* keys;
        const char* what;
    };
    // Every row here is pressed for real by tests/e2e/run_keys.py, which fails on a row it does not know.
    static const K left[] = {{"Ctrl F, /", "Search everything"}, {"Ctrl Shift F", "Search inside files"}, {"Ctrl L, F6", "Type a path"},
                             {"Ctrl I", "Filter this folder"}, {"Alt ← / →", "Back / forward"}, {"Alt ↑, Backspace", "Up one folder"},
                             {"Alt Home", "Home"}, {"Ctrl P", "Go to the sidebar"}, {"Ctrl N", "New window"},
                             {"Ctrl T / W", "New / close tab"}, {"Ctrl Shift T", "Reopen closed tab"}, {"Ctrl Tab, PgUp/Dn", "Next / previous tab"},
                             {"Alt 1…9, 0", "Go to a tab, the last"}, {"F3, Tab", "Split view, other pane"}, {"Shift F5 / F6", "Copy / move to other pane"},
                             {"Shift F3", "Pane to a new window"}, {"F9 / F11", "Sidebar / preview"}, {"F10", "Menu"},
                             {"Ctrl 1 2 3", "Details, icons, compact"}, {"Ctrl + / − / 0", "Bigger, smaller, normal"}, {"F12", "Thumbnails"},
                             {"Ctrl H", "Hidden files"}};
    static const K right[] = {{"Enter", "Open"}, {"Ctrl / Shift Enter", "Open in new tab / window"}, {"Alt Enter, Alt click", "Properties"},
                              {"F2", "Rename (several: batch)"}, {"Ctrl C / X / V", "Copy / cut / paste"}, {"Ctrl Shift D", "Duplicate"},
                              {"Ctrl M", "Create link"}, {"Ctrl Shift C", "Copy the path"}, {"Delete", "Move to Trash"},
                              {"Shift Delete", "Delete forever"}, {"Ctrl Z / Y", "Undo / redo"}, {"Ctrl Shift N", "New folder"},
                              {"Ctrl Alt N", "New file"}, {"Ctrl A", "Select all"}, {"Ctrl Shift A", "Invert the selection"},
                              {"Ctrl ↑ ↓, Space", "Pick items one by one"}, {"Ctrl D", "Bookmark folder"}, {"Shift F10", "Menu of the selection"},
                              {"F4", "Terminal here"}, {"Ctrl U", "Disk usage"}, {"F5", "Reload"}, {"Ctrl ,", "Settings"}};
    constexpr int kRows = 22;
    static_assert(IM_ARRAYSIZE(left) == kRows && IM_ARRAYSIZE(right) == kRows);
    float x = cursorX(), y = cursorY(), w = contentW();
    float colW = (w - D(20)) * 0.5f;
    auto col = [&](const K* ks, size_t n, float cx) {
        for (size_t i = 0; i < n; ++i) {
            float ry = y + i * D(26);
            float kw = textWidth(ks[i].keys, Weight::Semi, sz::small) + D(14);
            rect(dl, cx, ry, cx + kw, ry + D(22), p.surface2, 6);
            ui::frame(dl, cx, ry, cx + kw, ry + D(22), p.border, 6);
            textMid(dl, cx + D(7), ry, ry + D(22), p.text, ks[i].keys, Weight::Semi, sz::small);
            textMid(dl, cx + std::max(kw, D(142)) + D(10), ry, ry + D(22), p.text2, ks[i].what, Weight::Regular, sz::small, colW - D(152));
        }
    };
    if (w < D(520)) {  // phones: one column, or every description ends in "…"
        colW = w;
        col(left, kRows, x);
        y += kRows * D(26) + D(10);
        col(right, kRows, x);
        advance(2 * kRows * D(26) + D(16));
    } else {
        col(left, kRows, x);
        col(right, kRows, x + colW + D(20));
        advance(kRows * D(26) + D(6));
    }
    para("Search tricks: ext:pdf  size:>100mb  dm:week  *.png  in:~/Work  a | b  !word  \"exact\"  content:\"text\"", p.muted, sz::small);
    endDialog();
}

}  // namespace

void drawDialogs(App& a) {
    nameDialog(a);
    deleteDialog(a);
    emptyTrashDialog(a);
    conflictDialog(a);
    propertiesDialog(a);
    openWithDialogDraw(a);
    batchDialog(a);
    settingsDialog(a);
    helpDialog(a);
}

void setSettingsRowLog(std::vector<SettingsRowLog>* log) { gSettingsRowLog = log; }

}  // namespace app
