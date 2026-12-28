// The window frame: sidebar column, toolbar (history, path bar, search), tabs, search filters,
// panes, status bar, jobs card, toasts. Plus the keyboard shortcuts.
#include <algorithm>
#include <cmath>

#include "app/columns.h"
#include "app/ui.h"
#include "fs/fmt.h"
#include "fs/places.h"
#include "imgui_internal.h"
#include "ui/fileicons.h"
#include "ui/widgets.h"

namespace app {

using namespace ui;
namespace fsx = burrow::fs;

float toolbarH() { return D(56); }
float statusH() { return D(30); }
bool narrow(const App& a) { return a.W / gS < 700; }

namespace {

float tabsH(const App& a) { return a.tabs.size() > 1 ? D(38) : 0; }

// Width the address bar needs to show the current folder's name whole (plus the "folders above" button).
float crumbNeed(const App& a, const Pane& p) {
    std::string label;
    bool ic = true;
    if (p.path == kTrashUri) label = "Trash";
    else if (p.path == a.home) label = "Home";
    else if (p.path == "/") label = "";
    else {
        label = fsx::baseName(p.path);
        ic = false;
    }
    float seg = (label.empty() ? 0 : textWidth(label, Weight::Semi, sz::body)) + (ic ? D(22) : 0) + D(16);
    return D(6) + D(42) + seg + D(38);
}

void drawBreadcrumb(App& a, Pane& p, float x, float y, float w, float h) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& c = pal();
    if (a.pathEditing) {
        InputOpts o;
        o.leading = Icon::Folder;
        o.autofocus = true;
        o.selectAll = true;
        o.hDp = h / gS;
        o.radiusDp = 10;
        InputResult r = textInput("pathedit", x, y, w, a.pathText, o);
        if (r.submitted) {
            std::string target = fsx::normalizePath(a.pathText, a.home);
            if (a.pathText == "trash:///" || a.pathText == "trash:") navigate(a, p, kTrashUri);
            else if (fsx::isDirectory(target)) navigate(a, p, target);
            else if (fsx::exists(target)) {
                navigate(a, p, fsx::parentPath(target));
                p.selectAfterLoad = target;
            } else toast(a, "No folder at " + target, "", nullptr, true);
            a.pathEditing = false;
        } else if (r.cancelled || (!r.active && !ImGui::IsWindowAppearing() && ImGui::IsMouseClicked(0) &&
                                   !ImGui::IsMouseHoveringRect(ImVec2(x, y), ImVec2(x + w, y + h)))) {
            a.pathEditing = false;
        }
        return;
    }
    rect(dl, x, y, x + w, y + h, c.surface2, 10);
    ui::frame(dl, x, y, x + w, y + h, c.borderSoft, 10);
    // Segments: Home / Computer / Trash root, then each folder.
    struct Seg {
        std::string label, path;
        Icon ic = Icon::None;
    };
    std::vector<Seg> segs;
    if (p.path == kTrashUri) {
        segs.push_back({"Trash", kTrashUri, Icon::Delete});
    } else {
        std::string rest;
        if (fsx::isUnderPath(p.path, a.home)) {
            segs.push_back({"Home", a.home, Icon::Home});
            rest = p.path.substr(a.home.size());
        } else {
            segs.push_back({"", "/", Icon::Computer});
            rest = p.path;
        }
        std::string acc = segs[0].path;
        for (auto& part : fsx::pathParts(rest)) {
            if (part == "/") continue;
            acc = fsx::joinPath(acc, part);
            segs.push_back({part, acc});
        }
    }
    // While searching the box itself says so; the crumbs keep showing the folder (the "In <folder>" scope).
    auto segW = [&](const Seg& s, bool last) {
        float tw = s.label.empty() ? 0 : textWidth(s.label, last ? Weight::Semi : Weight::Regular, sz::body);
        return tw + (s.ic != Icon::None ? D(22) : 0) + D(16);
    };
    float avail = w - D(40);
    float total = 0;
    for (size_t i = 0; i < segs.size(); ++i) total += segW(segs[i], i + 1 == segs.size()) + D(14);
    size_t first = 0;
    while (total > avail && first + 1 < segs.size()) {
        total -= segW(segs[first], false) + D(14);
        ++first;
    }
    float cx = x + D(6);
    if (first > 0) {
        if (iconButton("crumbmore", cx, y + (h - D(28)) * 0.5f, Icon::MoreHoriz, "Folders above", false, true, 28, 18))
            openMenu("crumb_more");
        cx += D(30);
        icon(dl, Icon::ChevronRight, cx + D(5), y + h * 0.5f, 16, c.faint);
        cx += D(12);
    }
    if (beginMenu("crumb_more")) {
        for (size_t i = 0; i < first; ++i)
            if (menuItem(segs[i].label.empty() ? "Computer" : segs[i].label.c_str(), segs[i].ic == Icon::None ? Icon::Folder : segs[i].ic))
                navigate(a, p, segs[i].path);
        endMenu();
    }
    for (size_t i = first; i < segs.size(); ++i) {
        const Seg& s = segs[i];
        bool last = i + 1 == segs.size();
        float sw = std::min(segW(s, last), x + w - D(36) - cx);
        if (last && sw < segW(s, last) - 0.5f) a.crumbCut = true;
        if (sw < D(24)) {
            a.crumbCut = true;
            break;
        }
        ImGui::SetCursorScreenPos(ImVec2(cx, y + D(4)));
        ImGui::PushID(int(i));
        bool clicked = ImGui::InvisibleButton("seg", ImVec2(sw, h - D(8)));
        bool hov = ImGui::IsItemHovered();
        bool dropHere = !a.dragging.empty() && hov && !s.path.empty() && s.path != p.path;
        if (dropHere) a.dropTarget = s.path;
        float hv = anim(ImGui::GetID("h"), (hov && !last) || dropHere ? 1.0f : 0.0f, 18.0f);
        if (hv > 0.01f) rect(dl, cx, y + D(4), cx + sw, y + h - D(4), dropHere ? c.accentSoft : withAlpha(c.hover, hv * 1.5f), 7);
        float tx = cx + D(8);
        ImU32 fg = last ? c.text : mix(c.text2, c.text, hv);
        if (s.ic != Icon::None) {
            icon(dl, s.ic, tx + D(9), y + h * 0.5f, 18, last ? c.accentText : fg);
            tx += D(22);
        }
        if (!s.label.empty())
            textMid(dl, tx, y, y + h, fg, s.label, last ? Weight::Semi : Weight::Regular, sz::body, cx + sw - tx - D(6));
        if (!s.path.empty() && (ImGui::IsItemClicked(ImGuiMouseButton_Middle) || (clicked && ImGui::GetIO().KeyCtrl)))
            openInTab(a, s.path, s.label.empty() ? displayName(a, s.path) : s.label);
        else if (clicked && !s.path.empty() && !last) navigate(a, p, s.path);
        if (hov && !last) handCursor();
        ImGui::PopID();
        cx += sw;
        if (!last) {
            icon(dl, Icon::ChevronRight, cx + D(7), y + h * 0.5f, 16, c.faint);
            cx += D(14);
        }
    }
    // Empty part of the pill = edit the path (like Dolphin/Nautilus).
    float restX = cx + D(4);
    float restW = x + w - restX;
    if (restW > D(8) && p.path != kTrashUri) {
        ImGui::SetCursorScreenPos(ImVec2(restX, y));
        if (ImGui::InvisibleButton("crumbedit", ImVec2(restW, h))) {
            a.pathEditing = true;
            a.pathText = fsx::tildePath(p.path, a.home);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
            icon(dl, Icon::Edit, x + w - D(18), y + h * 0.5f, 16, c.muted);
        }
        tooltip("Type a path", "Ctrl+L");
    }
}

void drawSearchBox(App& a, Pane& p, float x, float y, float w, float h) {
    InputOpts o;
    o.leading = Icon::Search;
    o.hint = narrow(a) ? "Search" : "Search everything";
    o.clearButton = true;
    o.hDp = h / gS;
    o.radiusDp = 10;
    o.enterSubmits = false;
    if (a.searchFocusReq) {
        focusInput("search");
        a.searchFocusReq = false;
    }
    if (!p.search.active && !ImGui::GetIO().WantTextInput) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        float kw = textWidth("Ctrl F", Weight::Regular, sz::caption) + D(10);
        if (w > D(220)) {
            rect(dl, x + w - kw - D(10), y + h * 0.5f - D(10), x + w - D(10), y + h * 0.5f + D(10), pal().surface, 5);
            textMid(dl, x + w - kw - D(5), y, y + h, pal().muted, "Ctrl F", Weight::Regular, sz::caption);
        }
    }
    o.escapeClears = true;
    InputResult r = textInput("search", x, y, w, p.search.text, o);
    if (r.active && !p.search.active) startSearch(a, p);
    if (r.changed) {
        if (!p.search.active) startSearch(a, p);
        searchChanged(a, p);
    }
    // Esc: ImGui clears the text first (EscapeClearsAll); Esc on an empty box leaves search.
    if (r.cancelled) stopSearch(a, p);
    if (r.active && (ImGui::IsKeyPressed(ImGuiKey_DownArrow) || ImGui::IsKeyPressed(ImGuiKey_Enter)) && !p.items.empty()) {
        ImGui::SetWindowFocus(nullptr);
        ImGui::ClearActiveID();
        selectOnly(p, p.items[0].path);
        p.scrollToFocus = true;
        if (ImGui::IsKeyPressed(ImGuiKey_Enter)) openItem(a, p, p.items[0]);
    }
}

void drawToolbar(App& a, float x0, float y0, float x1) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& c = pal();
    Pane& p = a.pane();
    float h = toolbarH();
    float by = y0 + (h - D(34)) * 0.5f;
    float x = x0 + D(10);
    bool phone = narrow(a);
    if (phone || !a.settings.showSidebar) {
        if (iconButton("drawer", x, by + D(1), Icon::Menu, phone ? "Places" : "Show sidebar", false, true, 32, 20, "F9")) {
            if (phone) a.drawerOpen = true;
            else a.settings.showSidebar = true;
        }
        x += D(36);
    }
    if (iconButton("back", x, by + D(1), Icon::ArrowBack, "Back", false, !p.back.empty(), 32, 20, "Alt+Left")) goBack(a, p);
    x += D(34);
    if (!phone) {
        if (iconButton("fwd", x, by + D(1), Icon::ArrowForward, "Forward", false, !p.forward.empty(), 32, 20, "Alt+Right"))
            goForward(a, p);
        x += D(34);
        if (iconButton("up", x, by + D(1), Icon::ArrowUpward, "Up one folder", false, p.path != "/", 32, 20, "Alt+Up"))
            goUp(a, p);
        x += D(38);
    }
    // Right-hand controls, laid out from the right edge.
    float rx = x1 - D(10);
    rx -= D(32);
    float moreX1 = rx + D(32), moreY1 = by + D(34);
    if (iconButton("more", rx, by + D(1), Icon::MoreVert, "Menu", false, true, 32, 20) || a.mainMenuReq) {
        a.mainMenuReq = false;
        openMenu("main_menu");
    }
    if (!phone) {
        rx -= D(36);
        if (iconButton("preview", rx, by + D(1), Icon::RightPanelOpen, "Preview pane", a.settings.showPreview, true, 32, 20, "F11"))
            a.settings.showPreview = !a.settings.showPreview;
        rx -= D(34);
        if (iconButton("split", rx, by + D(1), Icon::VerticalSplit, "Split view", a.tab().split, true, 32, 20, "F3")) toggleSplit(a);
        int v = int(viewMode(a));
        rx -= D(106);
        if (segmented("viewmode", rx, by + D(1), {}, {Icon::ViewList, Icon::GridView, Icon::ViewAgenda}, v, 32, 32)) {
            a.settings.view = v == 0 ? "details" : v == 1 ? "grid" : "compact";
            a.settings.save();
        }
        rx -= D(10);
    }
    if (phone) {
        if (p.search.active) {
            drawSearchBox(a, p, x, by, rx - x - D(4), D(34));
        } else {
            rx -= D(34);
            if (iconButton("searchbtn", rx, by + D(1), Icon::Search, "Search", false, true, 32, 20)) startSearch(a, p);
            drawBreadcrumb(a, p, x, by, rx - x - D(6), D(34));
        }
    } else {
        float sw = std::clamp((rx - x) * 0.36f, D(200), D(380));
        // The current folder's name comes first: the search box gives up width (down to 150) before
        // the address bar cuts it to "Docu…".
        float need = crumbNeed(a, p), crumbW = rx - sw - x - D(10);
        if (crumbW < need) sw = std::max(D(150), sw - (need - crumbW));
        drawSearchBox(a, p, rx - sw, by, sw, D(34));
        drawBreadcrumb(a, p, x, by, rx - sw - x - D(10), D(34));
    }
    hline(dl, x0, x1, y0 + h - D(1), c.borderSoft);

    // Drops down from the ⋮ button (not from wherever the pointer was), right edges aligned.
    ImGui::SetNextWindowPos(ImVec2(moreX1, moreY1 + D(4)), ImGuiCond_Appearing, ImVec2(1, 0));
    if (beginMenu("main_menu", 250)) {
        if (menuItem("New tab", Icon::Tab, "Ctrl+T")) newTab(a, p.path == kTrashUri ? a.home : p.path);
        if (menuItem("New window", Icon::OpenInNew, "Ctrl+N")) newWindow(a, p.path);
        if (!a.closedTabs.empty() && menuItem("Reopen closed tab", Icon::History, "Ctrl+Shift+T")) reopenTab(a);
        if (menuItem("New folder", Icon::CreateNewFolder, "Ctrl+Shift+N", !p.search.active && p.path != kTrashUri)) startNewFolder(a, p, false);
        if (menuItem("New file", Icon::NoteAdd, "Ctrl+Alt+N", !p.search.active && p.path != kTrashUri)) startNewFolder(a, p, true);
        menuSeparator();
        if (phone) {
            if (menuSub("View", Icon::GridView)) {
                if (menuItem("Details", Icon::ViewList, "Ctrl+1", true, false, a.settings.view == "details")) a.settings.view = "details";
                if (menuItem("Icons", Icon::GridView, "Ctrl+2", true, false, a.settings.view == "grid")) a.settings.view = "grid";
                if (menuItem("Compact", Icon::ViewAgenda, "Ctrl+3", true, false, a.settings.view == "compact")) a.settings.view = "compact";
                menuSubEnd();
            }
        }
        if (menuSub("Sort by", Icon::Sort)) {
            for (auto& s : colDefs()) {
                if (!colAvailable(p, s.col) || s.col == Col::Location) continue;
                if (menuItem(s.label, Icon::None, nullptr, true, false, a.settings.sort == s.id)) {
                    a.settings.sort = s.id;
                    applyView(a);
                }
            }
            menuSeparator();
            if (menuItem("Ascending", Icon::None, nullptr, true, false, !a.settings.sortDesc)) {
                a.settings.sortDesc = false;
                applyView(a);
            }
            if (menuItem("Descending", Icon::None, nullptr, true, false, a.settings.sortDesc)) {
                a.settings.sortDesc = true;
                applyView(a);
            }
            menuSeparator();
            if (menuItem("Folders first", Icon::None, nullptr, true, false, a.settings.foldersFirst)) {
                a.settings.foldersFirst = !a.settings.foldersFirst;
                applyView(a);
            }
            menuSubEnd();
        }
        if (!phone && (p.search.active || viewMode(a) == ViewMode::Details) && menuSub("Columns", Icon::TableChart)) {
            columnMenuItems(a, p);
            menuSubEnd();
        }
        if (menuItem("Show hidden files", Icon::Visibility, "Ctrl+H", true, false, a.settings.showHidden)) {
            a.settings.showHidden = !a.settings.showHidden;
            applyView(a);
        }
        if (!phone && menuItem("Sidebar", Icon::ViewSidebar, "F9", true, false, a.settings.showSidebar))
            a.settings.showSidebar = !a.settings.showSidebar;
        menuSeparator();
        if (menuItem("Disk usage", Icon::PieChart, "Ctrl+U", p.path != kTrashUri, false, p.usage != nullptr)) {
            if (p.usage) closeUsage(a, p);
            else openUsage(a, p, p.path);
        }
        if (menuItem("Open terminal here", Icon::Terminal, "F4")) openTerminalHere(a, p);
        if (menuItem("Undo", Icon::Undo, "Ctrl+Z", !a.undo.empty())) undoLast(a);
        if (menuItem("Redo", Icon::Redo, "Ctrl+Y", !a.redo.empty())) redoLast(a);
        menuSeparator();
        if (menuItem("Settings", Icon::Settings, "Ctrl+,")) a.dlg.settingsOpen = true;
        if (menuItem("Keyboard shortcuts", Icon::Keyboard, "F1")) a.dlg.helpOpen = true;
        endMenu();
    }
}

void drawTabs(App& a, float x0, float y0, float x1) {
    if (a.tabs.size() <= 1) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& c = pal();
    float h = tabsH(a);
    rect(dl, x0, y0, x1, y0 + h, c.bg);
    float avail = x1 - x0 - D(50);
    float tw = std::clamp(avail / float(a.tabs.size()), D(90), D(220));
    float x = x0 + D(8);
    int closeIdx = -1;
    for (size_t i = 0; i < a.tabs.size(); ++i) {
        Pane& p = a.tabs[i].panes[0];
        bool active = int(i) == a.activeTab;
        ImGui::PushID(int(i));
        ImGui::SetCursorScreenPos(ImVec2(x, y0 + D(4)));
        bool clicked = ImGui::InvisibleButton("tab", ImVec2(tw - D(4), h - D(4)));
        bool hov = ImGui::IsItemHovered();
        if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) closeIdx = int(i);
        if (clicked) a.activeTab = int(i);
        bool drop = !a.dragging.empty() && hov;
        if (drop) a.dropTarget = p.path;
        float hv = anim(ImGui::GetID("h"), hov ? 1.0f : 0.0f, 18.0f);
        ImU32 bg = active ? c.surface : withAlpha(c.hover, hv * 1.5f);
        if (drop) bg = c.accentSoft;
        rect(dl, x, y0 + D(5), x + tw - D(4), y0 + h, bg, 8, ImDrawFlags_RoundCornersTop);
        if (active) rect(dl, x + D(10), y0 + h - D(2), x + tw - D(14), y0 + h, c.accent, 1);
        drawFileIcon(dl, x + D(18), y0 + h * 0.5f + D(2), D(18), fsx::FileKind::Folder, "");
        Pane& tp = a.tabs[i].pane();
        std::string label = tp.search.active ? "Search: " + tp.search.text
                            : tp.usage      ? "Usage: " + displayName(a, tp.usage->root)
                                            : displayName(a, p.path);
        textMid(dl, x + D(34), y0 + D(4), y0 + h, active ? c.text : c.text2, label, active ? Weight::Semi : Weight::Regular,
                sz::small, tw - D(34) - D(30));
        tooltip(fsx::tildePath(p.path, a.home).c_str());
        if (hov || active) {
            if (iconButton("x", x + tw - D(30), y0 + D(9), Icon::Close, "Close tab", false, true, 22, 15, "Ctrl+W")) closeIdx = int(i);
        }
        ImGui::PopID();
        x += tw;
    }
    if (iconButton("newtab", x + D(2), y0 + D(7), Icon::Add, "New tab", false, true, 28, 18, "Ctrl+T"))
        newTab(a, a.pane().path == kTrashUri ? a.home : a.pane().path);
    // Wheel over the tabs switches, a double click on the empty part opens one.
    if (ImGui::IsMouseHoveringRect(ImVec2(x0, y0), ImVec2(x1, y0 + h)) && ImGui::IsWindowHovered()) {
        float wheel = ImGui::GetIO().MouseWheel;
        if (wheel != 0) a.activeTab = std::clamp(a.activeTab + (wheel < 0 ? 1 : -1), 0, int(a.tabs.size()) - 1);
        if (!ImGui::IsAnyItemHovered() && ImGui::IsMouseDoubleClicked(0)) newTab(a, a.pane().path == kTrashUri ? a.home : a.pane().path);
    }
    if (closeIdx >= 0) closeTab(a, closeIdx);
}

void drawSearchFilters(App& a, Pane& p, float x0, float y0, float x1, float& usedH) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& c = pal();
    SearchState& s = p.search;
    float x = x0 + D(14), y = y0 + D(8);
    float rowH = D(28), gap = D(6);
    auto wrap = [&](float w) {
        if (x + w > x1 - D(12) && x > x0 + D(20)) {
            x = x0 + D(14);
            y += rowH + gap;
        }
    };
    std::string here = p.path == kTrashUri ? "this folder" : displayName(a, p.path);
    std::vector<std::string> scopes = {"Everywhere", "In " + elide(here, D(140), Weight::Semi, sz::small, false)};
    int scope = s.scope;
    float segW = textWidth(scopes[0], Weight::Semi, sz::small) + textWidth(scopes[1], Weight::Semi, sz::small) + D(50);
    wrap(segW);
    if (segmented("scope", x, y, scopes, {}, scope, 0, 28)) {
        s.scope = scope;
        searchChanged(a, p);
    }
    x += segW + D(12);
    static const char* kinds[] = {"All", "Folders", "Documents", "Pictures", "Videos", "Audio", "Code", "Archives"};
    static const Icon kindIcons[] = {Icon::None, Icon::Folder, Icon::Article, Icon::Image, Icon::Movie, Icon::MusicNote, Icon::Code, Icon::FolderZip};
    for (int i = 0; i < 8; ++i) {
        float w = chipWidth(kinds[i], kindIcons[i]);
        wrap(w);
        ImGui::PushID(i);
        if (chip("kind", x, y, kinds[i], s.kind == i, kindIcons[i])) {
            s.kind = i;
            searchChanged(a, p);
        }
        ImGui::PopID();
        x += w + gap;
    }
    static const char* whens[] = {"Any time", "Today", "This week", "This month", "This year"};
    float ww = chipWidth(whens[s.when], Icon::Schedule, true);
    wrap(ww);
    if (chip("when", x, y, whens[s.when], s.when != 0, Icon::Schedule, 28, true)) openMenu("when_menu");
    if (beginMenu("when_menu", 180)) {
        for (int i = 0; i < 5; ++i)
            if (menuItem(whens[i], Icon::None, nullptr, true, false, s.when == i)) {
                s.when = i;
                searchChanged(a, p);
            }
        endMenu();
    }
    x += ww + gap;
    float cw = chipWidth("File contents", Icon::FindInPage);
    wrap(cw);
    if (chip("contents", x, y, "File contents", s.contents, Icon::FindInPage)) {
        s.contents = !s.contents;
        searchChanged(a, p);
    }
    tooltip("Also look inside text files for the words");
    x += cw + gap;
    usedH = y + rowH + D(8) - y0;
    hline(dl, x0, x1, y0 + usedH - D(1), c.borderSoft);
}

void drawStatus(App& a, float x0, float y0, float x1) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& c = pal();
    Pane& p = a.pane();
    float h = statusH();
    hline(dl, x0, x1, y0, c.borderSoft);
    std::string left;
    if (p.usage) {
        const auto& u = *p.usage;
        if (!u.scan->done) left = "Scanning…  " + fsx::formatCount(u.scan->files) + " files";
        else if (u.scan->error.empty()) left = "Disk usage  ·  " + fsx::formatBytes(u.scan->tree.nodes[0].size) + " in " +
                                               fsx::plural(u.scan->tree.nodes[0].files, "file", "files");
    } else if (p.search.active) {
        if (p.search.waiting) left = "Searching…";
        else if (!p.search.text.empty() || p.search.kind || p.search.when)
            left = fsx::plural(p.search.total, "result", "results");
    } else {
        size_t folders = 0, files = 0;
        for (auto& it : p.items) (it.dir ? folders : files)++;
        left = fsx::plural(folders, "folder", "folders") + ", " + fsx::plural(files, "file", "files");
    }
    auto sel = p.usage ? std::vector<const Item*>{} : selectedItems(p);
    if (!sel.empty()) {
        uint64_t bytes = 0;
        bool anyDir = false;
        for (auto* it : sel) {
            bytes += it->dir ? 0 : it->size;
            anyDir |= it->dir;
        }
        left += "  ·  " + fsx::plural(sel.size(), "selected", "selected");
        if (bytes || !anyDir) left += " (" + fsx::formatBytes(bytes) + (anyDir ? " + folders" : "") + ")";
    }
    textMid(dl, x0 + D(14), y0, y0 + h, c.muted, left, Weight::Regular, sz::small, (x1 - x0) * 0.6f);
    // Right: free space + index state.
    float rx = x1 - D(14);
    if (!a.selftest) {
        burrow::EngineStatus st = a.searcher.status();
        bool up = a.searcher.serviceUp();
        std::string idx = !up ? "Index offline" : st.scanning ? "Indexing " + fsx::formatCount(st.scanned) + "…"
                                                              : "Index " + fsx::formatCount(st.entries) + " items";
        float iw = textWidth(idx, Weight::Regular, sz::small);
        rx -= iw;
        textMid(dl, rx, y0, y0 + h, c.muted, idx, Weight::Regular, sz::small);
        ImU32 dot = !up ? c.danger : st.scanning ? c.warn : c.ok;
        if (st.scanning) {
            float pulse = 0.5f + 0.5f * std::sin(float(nowSec() * 4));
            dl->AddCircleFilled(ImVec2(rx - D(9), y0 + h * 0.5f), D(3.5f), withAlpha(dot, 0.5f + 0.5f * pulse));
            keepAnimating(nowSec() + 0.25);
        } else {
            dl->AddCircleFilled(ImVec2(rx - D(9), y0 + h * 0.5f), D(3.5f), dot);
        }
        rx -= D(28);
    }
    if (p.space.total > 0 && !p.search.active) {
        std::string free = fsx::formatBytes(p.space.free) + " free";
        float fw = textWidth(free, Weight::Regular, sz::small);
        rx -= fw;
        textMid(dl, rx, y0, y0 + h, c.muted, free, Weight::Regular, sz::small);
        float frac = 1.0f - float(double(p.space.free) / double(p.space.total));
        progressBar(dl, rx - D(70), y0 + h * 0.5f - D(2), rx - D(10), D(4), frac);
    }
}

void drawJobs(App& a, float x1, float y1) {
    auto jobs = a.jobs.jobs();
    std::vector<std::shared_ptr<fsx::Job>> active;
    for (auto& j : jobs)
        if (j->state == fsx::JobState::Running || j->state == fsx::JobState::Paused || j->state == fsx::JobState::AskConflict)
            active.push_back(j);
    if (active.empty()) return;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const Palette& c = pal();
    float w = std::min(D(360), a.W - D(24));
    float rowH = D(64);
    float h = rowH * float(active.size()) + D(12);
    float x0 = x1 - w - D(14), y0 = y1 - h - D(14);
    float t = anim(ImHashStr("jobscard"), 1.0f, 12.0f, 0.0f);
    y0 += (1.0f - t) * D(20);
    shadow(dl, x0, y0, x0 + w, y0 + h, 12, 18, 0.45f * t);
    rect(dl, x0, y0, x0 + w, y0 + h, withAlpha(c.raised, t), 12);
    ui::frame(dl, x0, y0, x0 + w, y0 + h, withAlpha(c.border, t), 12);
    ImGui::SetNextWindowPos(ImVec2(x0, y0));
    ImGui::SetNextWindowSize(ImVec2(w, h));
    ImGui::Begin("##jobs", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
    float y = y0 + D(6);
    for (auto& j : active) {
        ImGui::PushID(j->id);
        ImDrawList* wl = ImGui::GetWindowDrawList();
        textFit(wl, x0 + D(14), y + D(8), w - D(90), c.text, j->title(), Weight::Semi, sz::small);
        uint64_t done = j->bytesDone, total = j->bytesTotal;
        float frac = total ? float(double(done) / double(total)) : (j->itemsTotal ? float(double(j->itemsDone) / double(j->itemsTotal)) : 0);
        bool indet = total == 0 && (j->kind == fsx::JobKind::Extract || j->kind == fsx::JobKind::Compress);
        progressBar(wl, x0 + D(14), y + D(30), x0 + w - D(80), D(5), frac, indet);
        double el = a.now - j->startedAt;
        std::string sub = total ? fsx::formatBytes(done) + " of " + fsx::formatBytes(total) : fsx::plural(j->itemsDone, "item", "items");
        if (total && el > 0.8) sub += "  ·  " + fsx::formatBytes(uint64_t(double(done) / el)) + "/s";
        std::string cur = fsx::baseName(j->currentFile());
        textFit(wl, x0 + D(14), y + D(41), w - D(94), c.muted, sub + (cur.empty() ? "" : "  ·  " + cur), Weight::Regular, sz::caption);
        bool paused = j->pause;
        if (iconButton("pause", x0 + w - D(72), y + D(16), paused ? Icon::PlayArrow : Icon::Pause, paused ? "Resume" : "Pause", false, true, 28, 18))
            j->pause = !paused;
        if (iconButton("stop", x0 + w - D(40), y + D(16), Icon::Close, "Stop", false, true, 28, 18)) {
            j->cancel = true;
            j->cv.notify_all();
        }
        ImGui::PopID();
        y += rowH;
    }
    ImGui::End();
    keepAnimating();
}

void drawToasts(App& a, float cx, float yBottom) {
    if (a.toasts.empty()) return;
    const Palette& c = pal();
    float y = yBottom - D(14);
    for (int i = int(a.toasts.size()) - 1; i >= 0; --i) {
        Toast& t = a.toasts[size_t(i)];
        float in = easeOutCubic(float((a.now - t.born) / 0.22));
        float out = 1.0f - easeOutCubic(float((a.now - t.until) / 0.25));
        float vis = std::clamp(std::min(in, a.now > t.until ? out : 1.0f), 0.0f, 1.0f);
        float tw = textWidth(t.text, Weight::Regular, sz::body);
        float aw = t.action.empty() ? 0 : textWidth(t.action, Weight::Semi, sz::body) + D(28);
        float w = std::min(tw + aw + D(56), a.W - D(24));  // icon 40 + text + 16 right pad (+ action)
        float h = D(44);
        float x0 = cx - w * 0.5f;
        float y0 = y - h + (1.0f - vis) * D(16);
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        shadow(dl, x0, y0, x0 + w, y0 + h, 10, 16, 0.5f * vis);
        rect(dl, x0, y0, x0 + w, y0 + h, withAlpha(c.tooltip, vis), 10);
        icon(dl, t.error ? Icon::Error : Icon::CheckCircle, x0 + D(22), y0 + h * 0.5f, 18, withAlpha(t.error ? c.danger : c.accent, vis));
        textMid(dl, x0 + D(40), y0, y0 + h, withAlpha(c.tooltipText, vis), t.text, Weight::Regular, sz::body, w - aw - D(52));
        if (!t.action.empty()) {
            ImGui::SetNextWindowPos(ImVec2(x0 + w - aw - D(6), y0 + D(6)));
            ImGui::SetNextWindowSize(ImVec2(aw, h - D(12)));
            std::string wid = "##toast" + std::to_string(t.id);
            ImGui::Begin(wid.c_str(), nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetCursorScreenPos(ImVec2(x0 + w - aw - D(6), y0 + D(6)));
            bool click = ImGui::InvisibleButton("act", ImVec2(aw, h - D(12)));
            bool hov = ImGui::IsItemHovered();
            handCursor();
            ImGui::End();
            if (hov) rect(dl, x0 + w - aw - D(6), y0 + D(6), x0 + w - D(6), y0 + h - D(6), withAlpha(c.accent, 0.18f * vis), 7);
            textMid(dl, x0 + w - aw + D(8), y0, y0 + h, withAlpha(mix(c.accent, rgb(0xFFFFFF), 0.25f), vis), t.action, Weight::Semi, sz::body);
            if (click && t.onAction) {
                auto fn = t.onAction;
                t.until = a.now;
                fn();
            }
        }
        if (vis < 1.0f) keepAnimating();
        y = y0 - D(8);
    }
}

}  // namespace

void drawApp(App& a) {
    ImGuiIO& io = ImGui::GetIO();
    a.W = io.DisplaySize.x;
    a.H = io.DisplaySize.y;
    float wdp = a.W / gS;
    a.layout = wdp < 700 ? Layout::Phone : wdp < 1050 ? Layout::Tablet : Layout::Desktop;
    const Palette& c = pal();
    a.dropShown.swap(a.dropTarget);
    a.dropTarget.clear();
    a.crumbCut = false;

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::Begin("##root", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
    ImGui::PopStyleVar(2);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    rect(dl, 0, 0, a.W, a.H, c.bg);

    bool phone = narrow(a);
    float sideTarget = (!phone && a.settings.showSidebar) ? D(a.layout == Layout::Tablet ? std::min(a.settings.sidebarWidth, 200.0f) : a.settings.sidebarWidth) : 0;
    float sideW = anim(ImHashStr("sidew"), sideTarget, 16.0f);
    if (sideW > D(4)) drawSidebar(a, 0, 0, sideW, a.H);
    float mx0 = sideW, mx1 = a.W;
    // Sidebar resize grip (inside the sidebar edge so it never steals clicks from the panes).
    if (sideW > D(100) && !phone) {
        ImGui::SetCursorScreenPos(ImVec2(sideW - D(5), toolbarH()));
        ImGui::InvisibleButton("sidegrip", ImVec2(D(5), a.H - toolbarH()));
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (ImGui::IsItemActive()) {
            a.settings.sidebarWidth = std::clamp((io.MousePos.x) / gS, 170.0f, 380.0f);
            animReset(ImHashStr("sidew"), D(a.settings.sidebarWidth));
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) a.settings.sidebarWidth = 228;
    }

    drawToolbar(a, mx0, 0, mx1);
    float y = toolbarH();
    drawTabs(a, mx0, y, mx1);
    y += tabsH(a);
    Pane& p = a.pane();
    if (p.search.active) {
        float fh = 0;
        drawSearchFilters(a, p, mx0, y, mx1, fh);
        y += fh;
    }
    float bottom = a.H - statusH();
    bool showPreview = a.settings.showPreview && a.layout == Layout::Desktop && !phone && !p.usage;  // the usage view needs the width
    float pvTarget = showPreview ? D(a.settings.previewWidth) : 0;
    float pvW = anim(ImHashStr("pvw"), pvTarget, 16.0f);
    float px1 = mx1 - pvW;
    Tab& t = a.tab();
    if (t.split && !phone) {
        float mid = (mx0 + px1) * 0.5f;
        drawPane(a, t, 0, mx0, y, mid, bottom);
        vline(dl, mid, y, bottom, c.border);
        drawPane(a, t, 1, mid + D(1), y, px1, bottom);
    } else {
        drawPane(a, t, t.split ? t.active : 0, mx0, y, px1, bottom);
    }
    if (pvW > D(8)) {
        vline(dl, px1, y, bottom, c.borderSoft);
        drawPreview(a, px1 + D(1), y, mx1, bottom);
    }
    drawStatus(a, mx0, bottom, mx1);

    // Phone drawer: the sidebar slides over the content.
    float dr = anim(ImHashStr("drawer"), (phone && a.drawerOpen) ? 1.0f : 0.0f, 16.0f);
    if (dr > 0.01f) {
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        fg->AddRectFilled(ImVec2(0, 0), ImVec2(a.W, a.H), withAlpha(c.scrim, dr));
        float dw = std::min(D(300), a.W * 0.84f);
        ImGui::SetNextWindowPos(ImVec2(-dw * (1.0f - dr), 0));
        ImGui::SetNextWindowSize(ImVec2(dw, a.H));
        ImGui::Begin("##drawer", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        drawSidebar(a, -dw * (1.0f - dr), 0, -dw * (1.0f - dr) + dw, a.H);
        bool inside = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
        ImGui::End();
        if (!inside && ImGui::IsMouseClicked(0) && dr > 0.9f) a.drawerOpen = false;
    }

    drawItemMenu(a);
    drawDragGhost(a);
    finishDrag(a);
    drawDialogs(a);
    drawJobs(a, a.W, bottom);
    drawToasts(a, (mx0 + mx1) * 0.5f, bottom);
    a.popupOpenAtEnd = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    ImGui::End();
}

bool handleShortcuts(App& a) {
    ImGuiIO& io = ImGui::GetIO();
    bool typing = io.WantTextInput;
    bool modal = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    auto key = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
    auto keyR = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, true); };
    bool ctrl = io.KeyCtrl, shift = io.KeyShift, alt = io.KeyAlt;
    Pane& p = a.pane();
    if (!a.dragging.empty() && key(ImGuiKey_Escape)) {
        cancelDrag(a);
        return true;
    }
    // Ctrl+P: the arrow keys walk through the sidebar until Enter, Esc, Tab or a click.
    if (a.placeCursor >= 0) {
        int n = int(a.placePaths.size());
        if (typing || modal || n == 0 || ImGui::IsMouseClicked(0) || !a.settings.showSidebar) a.placeCursor = -1;
        else if (keyR(ImGuiKey_DownArrow)) { a.placeCursor = (a.placeCursor + 1) % n; return true; }
        else if (keyR(ImGuiKey_UpArrow)) { a.placeCursor = (a.placeCursor + n - 1) % n; return true; }
        else if (key(ImGuiKey_Home)) { a.placeCursor = 0; return true; }
        else if (key(ImGuiKey_End)) { a.placeCursor = n - 1; return true; }
        else if (key(ImGuiKey_Enter) || key(ImGuiKey_KeypadEnter)) {
            std::string to = a.placePaths[size_t(std::min(a.placeCursor, n - 1))];
            a.placeCursor = -1;
            a.placeEnter = true;  // this Enter is used up: it must not open the first file as well
            if (ctrl) openInTab(a, to, displayName(a, to));
            else navigate(a, p, to);
            return true;
        } else if (key(ImGuiKey_Escape) || key(ImGuiKey_Tab)) {
            a.placeCursor = -1;
            ImGui::NavMoveRequestCancel();
            return true;
        }
    }
    a.placeEnter = false;
    // These work even while typing in the search box.
    if (ctrl && shift && key(ImGuiKey_F)) {  // straight to searching inside files
        startSearch(a, p);
        p.search.contents = true;
        searchChanged(a, p);
        return true;
    }
    if ((ctrl && (key(ImGuiKey_F) || key(ImGuiKey_E))) || (!ctrl && !alt && !shift && !typing && !modal && (key(ImGuiKey_Slash) || key(ImGuiKey_KeypadDivide)))) {
        startSearch(a, p);
        return true;
    }
    bool plain = !ctrl && !alt && !typing && !modal;
    if ((ctrl && key(ImGuiKey_L)) || (alt && key(ImGuiKey_D)) || (key(ImGuiKey_F6) && !shift && !modal)) {
        a.pathEditing = true;
        a.pathText = fsx::tildePath(p.path, a.home);
        return true;
    }
    if (ctrl && shift && key(ImGuiKey_T) && !modal) {
        reopenTab(a);
        return true;
    }
    if (ctrl && key(ImGuiKey_T) && !modal) {
        newTab(a, p.path == kTrashUri ? a.home : p.path);
        return true;
    }
    if (ctrl && key(ImGuiKey_W) && !modal) {
        if (shift) a.quit = true;
        else closeTab(a, a.activeTab);
        return true;
    }
    if (ctrl && key(ImGuiKey_Q)) {
        a.quit = true;
        return true;
    }
    if (ctrl && !shift && !alt && key(ImGuiKey_N) && !modal) {
        newWindow(a, p.path);
        return true;
    }
    int nt = int(a.tabs.size());
    if (ctrl && shift && !modal && (key(ImGuiKey_PageUp) || key(ImGuiKey_PageDown))) {
        moveTab(a, key(ImGuiKey_PageUp) ? -1 : 1);
        return true;
    }
    if (ctrl && !modal && (key(ImGuiKey_Tab) || key(ImGuiKey_PageUp) || key(ImGuiKey_PageDown))) {
        bool back = key(ImGuiKey_PageUp) || (shift && key(ImGuiKey_Tab));
        a.activeTab = (a.activeTab + (back ? nt - 1 : 1)) % nt;
        return true;
    }
    if (alt && !ctrl && !modal && key(ImGuiKey_0)) {
        a.activeTab = nt - 1;
        return true;
    }
    if (alt && !ctrl && !modal)
        for (int i = 0; i < 9; ++i)
            if (key(ImGuiKey(ImGuiKey_1 + i))) {
                a.activeTab = i == 8 ? nt - 1 : std::min(i, nt - 1);  // Alt+9 = last tab, like browsers
                return true;
            }
    // Split view: Tab goes to the other pane.
    if (plain && a.tab().split && key(ImGuiKey_Tab)) {
        a.tab().active ^= 1;
        ImGui::NavMoveRequestCancel();  // or ImGui moves on to the next text box
        return true;
    }
    if (typing || modal) return false;
    // ImGui closes an open menu on Esc before we get here: that Esc must not also act on the view behind it.
    if (a.popupOpenAtEnd && key(ImGuiKey_Escape)) return true;
    if (p.usage && usageShortcuts(a, p)) return true;
    if (key(ImGuiKey_F1)) a.dlg.helpOpen = true;
    else if (ctrl && !shift && key(ImGuiKey_P)) {
        a.settings.showSidebar = true;
        a.placeCursor = 0;
        for (size_t i = 0; i < a.placePaths.size(); ++i)
            if (a.placePaths[i] == p.path) a.placeCursor = int(i);
    }
    else if (ctrl && !shift && key(ImGuiKey_M)) linkSelection(a, p);
    else if (shift && key(ImGuiKey_F5)) sendToOtherPane(a, true);
    else if (shift && key(ImGuiKey_F6)) sendToOtherPane(a, false);
    else if (ctrl && !shift && key(ImGuiKey_F3)) {
        if (a.tab().split) a.tab().active ^= 1;
    } else if (shift && key(ImGuiKey_F3)) {  // the active pane becomes its own window, or tab with Ctrl
        if (a.tab().split) {
            std::string path = p.path;
            a.tab().active ^= 1;  // toggleSplit keeps the active side
            toggleSplit(a);
            if (ctrl) newTab(a, path);
            else newWindow(a, path);
        }
    } else if (key(ImGuiKey_F12)) {
        a.settings.thumbnails = !a.settings.thumbnails;
        toast(a, a.settings.thumbnails ? "Showing thumbnails" : "Showing icons instead of thumbnails");
    }
    else if (ctrl && key(ImGuiKey_U)) {
        if (p.usage) closeUsage(a, p);
        else openUsage(a, p, p.path);
    }
    else if (ctrl && key(ImGuiKey_Comma)) a.dlg.settingsOpen = true;
    else if (key(ImGuiKey_F2)) startRename(a, p);
    else if (key(ImGuiKey_F3)) toggleSplit(a);
    else if (key(ImGuiKey_F4)) openTerminalHere(a, p);
    else if (key(ImGuiKey_F5) || (ctrl && key(ImGuiKey_R))) {
        reload(a, p);
        refreshPlaces(a, true);
    } else if (key(ImGuiKey_F9)) a.settings.showSidebar = !a.settings.showSidebar;
    else if (key(ImGuiKey_F11)) a.settings.showPreview = !a.settings.showPreview;
    else if ((ctrl && key(ImGuiKey_H)) || (alt && key(ImGuiKey_Period))) {
        a.settings.showHidden = !a.settings.showHidden;
        applyView(a);
        toast(a, a.settings.showHidden ? "Showing hidden files" : "Hiding hidden files");
    } else if (ctrl && shift && key(ImGuiKey_A)) invertSelection(p);
    else if (ctrl && key(ImGuiKey_A)) selectAll(p);
    else if (key(ImGuiKey_F10) && !shift) a.mainMenuReq = true;
    else if (ctrl && (shift || alt) && key(ImGuiKey_C)) copyPathToClipboard(a, p);
    else if (ctrl && shift && key(ImGuiKey_D)) duplicateSelection(a, p);
    else if (ctrl && alt && key(ImGuiKey_N)) startNewFolder(a, p, true);
    else if (ctrl && key(ImGuiKey_Insert)) copySelection(a, false);
    else if (shift && key(ImGuiKey_Insert)) paste(a, p);
    else if (ctrl && key(ImGuiKey_C)) copySelection(a, false);
    else if (ctrl && key(ImGuiKey_X)) copySelection(a, true);
    else if (ctrl && key(ImGuiKey_V)) paste(a, p);
    else if (ctrl && (key(ImGuiKey_Y) || (shift && key(ImGuiKey_Z)))) redoLast(a);
    else if (ctrl && key(ImGuiKey_Z)) undoLast(a);
    else if (ctrl && shift && key(ImGuiKey_N)) startNewFolder(a, p, false);
    else if (ctrl && key(ImGuiKey_D)) bookmarkToggle(a, p.path);
    else if (ctrl && key(ImGuiKey_I)) {
        p.filterOpen = true;
        focusInput("filter");
    } else if (ctrl && key(ImGuiKey_1)) a.settings.view = "details";
    else if (ctrl && key(ImGuiKey_2)) a.settings.view = "grid";
    else if (ctrl && key(ImGuiKey_3)) a.settings.view = "compact";
    else if (ctrl && (key(ImGuiKey_Equal) || key(ImGuiKey_KeypadAdd))) a.settings.zoom = std::min(2.5f, a.settings.zoom + 0.1f);
    else if (ctrl && (key(ImGuiKey_Minus) || key(ImGuiKey_KeypadSubtract))) a.settings.zoom = std::max(0.7f, a.settings.zoom - 0.1f);
    else if (ctrl && key(ImGuiKey_0)) a.settings.zoom = 1.0f;
    else if ((alt && key(ImGuiKey_LeftArrow)) || key(ImGuiKey_AppBack)) goBack(a, p);
    else if ((alt && key(ImGuiKey_RightArrow)) || key(ImGuiKey_AppForward)) goForward(a, p);
    else if ((alt && key(ImGuiKey_UpArrow)) || key(ImGuiKey_Backspace)) goUp(a, p);
    else if (alt && key(ImGuiKey_Home)) navigate(a, p, a.home);
    else if (alt && (key(ImGuiKey_Enter) || key(ImGuiKey_KeypadEnter))) openProperties(a, selection(p).empty() ? std::vector<std::string>{p.path} : selection(p));
    else if (shift && key(ImGuiKey_Delete)) deleteSelectionForever(a, p, false);
    else if (key(ImGuiKey_Delete)) trashSelection(a, p);
    else if (keyR(ImGuiKey_MouseX1)) goBack(a, p);
    else if (key(ImGuiKey_Escape)) {
        if (p.search.active) stopSearch(a, p);
        else if (!p.filter.empty() || p.filterOpen) {
            p.filter.clear();
            p.filterOpen = false;
            reload(a, p);
        } else p.selected.clear();
    } else return false;
    return true;
}

}  // namespace app
