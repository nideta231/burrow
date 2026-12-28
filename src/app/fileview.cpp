// The file view of one pane: details / icons / compact layouts, search results, empty and
// error states, selection (click, Ctrl, Shift, rubber band, keyboard), inline rename,
// drag and drop, and the context menus.
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>

#include "app/columns.h"
#include "app/ui.h"
#include "fs/archive.h"
#include "fs/fmt.h"
#include "fs/launch.h"
#include "fs/thumbs.h"
#include "imgui_internal.h"
#include "ui/fileicons.h"
#include "ui/widgets.h"

namespace app {

using namespace ui;
namespace fsx = burrow::fs;

namespace {

IconStyle styleFor(App& a, const Item& it) {
    IconStyle s;
    s.hidden = it.hidden;
    s.link = it.link;
    if (it.dir) s.overlay = placeGlyph(it.name, it.path);
    s.open = !a.dragging.empty() && a.dropShown == it.path;
    return s;
}

void drawIconFor(App& a, ImDrawList* dl, const Item& it, float cx, float cy, float s, bool allowThumb) {
    ImTextureID tex = 0;
    float aspect = 1;
    if (allowThumb && a.settings.thumbnails && !it.dir && !a.selftest && thumbnailable(it.name))
        tex = a.thumbs.get(it.path, it.mtime, it.size, s > D(96), &aspect);
    drawFileIcon(dl, cx, cy, s, it.kind, it.ext, styleFor(a, it), tex, aspect);
}

// ---- click / drag selection ----

void clickItem(App& a, Pane& p, const Item& it, bool ctrl, bool shift) {
    if (shift && !p.anchor.empty()) {
        int ai = -1, bi = -1;
        for (size_t i = 0; i < p.items.size(); ++i) {
            if (p.items[i].path == p.anchor) ai = int(i);
            if (p.items[i].path == it.path) bi = int(i);
        }
        if (ai >= 0 && bi >= 0) {
            if (!ctrl) p.selected.clear();
            for (int i = std::min(ai, bi); i <= std::max(ai, bi); ++i) p.selected.insert(p.items[size_t(i)].path);
        }
        p.focus = it.path;
        return;
    }
    if (ctrl) {
        if (p.selected.count(it.path)) p.selected.erase(it.path);
        else p.selected.insert(it.path);
        p.focus = p.anchor = it.path;
        return;
    }
    selectOnly(p, it.path);
}

struct RowHit {
    bool pressed = false, released = false, doubleClicked = false, rightClicked = false, middleClicked = false,
         hovered = false, dragStart = false, longPressed = false;
};

// Press time of the last long press, so its release does not also open the item.
double gLongPressAt = -1;

// Long press on touch = right click: fires once per press, after 0.5 s without moving.
bool longPressNow(const App& a) {
    if (!touchInput(a) || !ImGui::IsItemActive()) return false;
    ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsMouseDragPastThreshold(0, D(8))) return false;
    if (io.MouseDownDuration[0] > 0.5f && gLongPressAt != io.MouseClickedTime[0]) {
        gLongPressAt = io.MouseClickedTime[0];
        return true;
    }
    if (io.MouseDownDuration[0] >= 0 && io.MouseDownDuration[0] < 0.5f) keepAnimating(nowSec() + 0.55);
    return false;
}

RowHit rowButton(const App& a, const char* id, float x, float y, float w, float h) {
    RowHit r;
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::InvisibleButton(id, ImVec2(w, h), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                                                  ImGuiButtonFlags_MouseButtonMiddle | ImGuiButtonFlags_PressedOnClick);
    r.hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    r.pressed = ImGui::IsItemClicked(ImGuiMouseButton_Left);
    r.rightClicked = ImGui::IsItemClicked(ImGuiMouseButton_Right);
    r.middleClicked = ImGui::IsItemClicked(ImGuiMouseButton_Middle);
    r.doubleClicked = r.hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    r.released = ImGui::IsItemDeactivated() && !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left);
    r.dragStart = ImGui::IsItemActive() && ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left, D(6));
    r.longPressed = longPressNow(a);
    // The finger lifting after a long press only ends it.
    if (r.released && gLongPressAt == ImGui::GetIO().MouseClickedTime[0]) r.released = false;
    return r;
}

void handleRow(App& a, Pane& p, int pane, const Item& it, const RowHit& h) {
    ImGuiIO& io = ImGui::GetIO();
    static std::string pendingSelectOnly;
    if (h.pressed || h.rightClicked || h.middleClicked || h.longPressed) {
        a.keyCursor = false;
        a.tab().active = pane;
        if (!p.renaming.empty() && p.renaming != it.path) commitRename(a, p);
    }
    static double altClickAt = -1;  // this press opened Properties: it neither opens nor drags the item
    if (h.pressed && io.KeyAlt) {
        if (!p.selected.count(it.path)) selectOnly(p, it.path);
        openProperties(a, selection(p));
        altClickAt = io.MouseClickedTime[0];
        return;
    }
    if (altClickAt == io.MouseClickedTime[0] && !h.rightClicked && !h.middleClicked) return;
    if (h.pressed) {
        bool sel = p.selected.count(it.path);
        // Pressing an already-selected item keeps the group (it may be dragged); a plain click
        // without a drag narrows to that item on release.
        if (sel && !io.KeyCtrl && !io.KeyShift) pendingSelectOnly = it.path;
        else clickItem(a, p, it, io.KeyCtrl, io.KeyShift);
        p.focus = it.path;
        if (!io.KeyShift) p.anchor = it.path;
        if (a.settings.singleClick && !io.KeyCtrl && !io.KeyShift && !a.touch) {
            // opened on release so a drag can still start
        }
    }
    if (h.released) {
        if (pendingSelectOnly == it.path) selectOnly(p, it.path);
        pendingSelectOnly.clear();
        if ((a.settings.singleClick || a.touch) && !io.KeyCtrl && !io.KeyShift && p.renaming.empty()) {
            Item copy = it;
            openItem(a, p, copy);
            return;
        }
    }
    if (h.doubleClicked && !a.settings.singleClick && !a.touch) {
        Item copy = it;
        openItem(a, p, copy, io.KeyCtrl);
        return;
    }
    if (h.middleClicked && it.dir) {
        Item copy = it;
        openItem(a, p, copy, true);
        return;
    }
    if (h.rightClicked || h.longPressed) {
        if (!p.selected.count(it.path)) selectOnly(p, it.path);
        a.pendingMenu = p.path == kTrashUri ? "trash_item" : "item";
        a.menuTarget = it.path;
        a.menuPane = pane;
    }
    if (h.dragStart && a.dragging.empty() && p.selected.count(it.path) && p.renaming.empty() && !touchInput(a)) {
        pendingSelectOnly.clear();
        a.dragging = p.path;
        a.dragPaths = selection(p);
    }
    // Drop target while something is being dragged over a folder that is not part of the drag.
    if (!a.dragging.empty() && h.hovered && it.dir && !std::count(a.dragPaths.begin(), a.dragPaths.end(), it.path))
        a.dropTarget = it.path;
}

void drawRowBackground(App& a, Pane& p, ImDrawList* dl, const Item& it, float x0, float y0, float x1, float y1,
                       bool hovered, bool activePane) {
    const Palette& c = pal();
    bool sel = p.selected.count(it.path);
    ImGuiID hid = ImHashStr(it.path.c_str());
    float hv = anim(hid ^ 0x51u, hovered ? 1.0f : 0.0f, 20.0f);
    float sv = anim(hid ^ 0x77u, sel ? 1.0f : 0.0f, 22.0f);
    bool drop = !a.dragging.empty() && a.dropShown == it.path;
    ImU32 bg = 0;
    if (sv > 0.01f) bg = withAlpha(activePane ? (hovered ? c.selectedHover : c.selected) : withAlpha(c.text, 0.10f), sv);
    else if (hv > 0.01f) bg = withAlpha(c.hover, hv * 1.6f);
    if (drop) bg = c.accentSoft;
    if (bg) rect(dl, x0, y0, x1, y1, bg, 7);
    if (drop) ui::frame(dl, x0, y0, x1, y1, c.accent, 7, 1.5f);
    if (p.focus == it.path && (ImGui::GetIO().NavVisible || a.keyCursor) && activePane)
        ui::frame(dl, x0, y0, x1, y1, withAlpha(c.accent, 0.6f), 7, 1.0f);
    if (a.clipboardCut && std::count(a.clipboard.begin(), a.clipboard.end(), it.path)) rect(dl, x0, y0, x1, y1, withAlpha(c.bg, 0.45f), 7);
}

bool drawRename(App& a, Pane& p, float x, float y, float w, float h) {
    InputOpts o;
    o.autofocus = true;
    o.selectStem = true;
    o.hDp = h / gS;
    o.radiusDp = 6;
    InputResult r = textInput("rename", x, y, w, p.renameText, o);
    if (r.submitted) {
        commitRename(a, p);
        return true;
    }
    if (r.cancelled) {
        p.renaming.clear();
        return true;
    }
    // Clicking elsewhere keeps the new name (like Dolphin).
    if (!r.active && !ImGui::IsWindowAppearing() && ImGui::IsMouseClicked(0) &&
        !ImGui::IsMouseHoveringRect(ImVec2(x, y), ImVec2(x + w, y + h)))
        commitRename(a, p);
    return false;
}

void drawEmpty(App& a, Pane& p, float x0, float y0, float x1, float y1) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& c = pal();
    float cx = (x0 + x1) * 0.5f, cy = y0 + (y1 - y0) * 0.38f;
    float t = easeOutCubic(float((a.now - p.shownAt) / 0.3));
    cy += (1 - t) * D(10);
    std::string title, sub;
    Icon ic = Icon::FolderOpen;
    bool search = p.search.active;
    if (!p.error.empty() && !search) {
        ic = Icon::Lock;
        title = p.error;
        sub = fsx::tildePath(p.path, a.home);
    } else if (search) {
        SearchState& s = p.search;
        if (!s.error.empty()) {
            ic = Icon::Warning;
            title = s.error;
            sub = "Search needs the Burrow index service (burrow daemon).";
        } else if (s.text.empty() && s.kind == 0 && s.when == 0) {
            ic = Icon::TravelExplore;
            title = "Search every file on your drives";
            sub = "Type a few letters of a name. Filters and tricks:";
        } else if (s.waiting || (s.contents && !s.contentDone)) {
            ic = Icon::ManageSearch;
            title = s.contents ? "Reading files…" : "Searching…";
            sub = s.contents ? fsx::formatCount(s.contentScanned) + " files read so far" : "";
            spinner(dl, cx, cy + D(64), D(10), c.accent);
        } else {
            ic = Icon::Search ;
            title = "Nothing matches \"" + s.text + "\"";
            sub = s.scope == 1 ? "Only this folder was searched." : (s.contents ? "No text file contains it." : "Check the spelling, or search inside files.");
        }
    } else if (p.path == kTrashUri) {
        ic = Icon::Delete;
        title = "The Trash is empty";
        sub = "Deleted files wait here until you empty it.";
    } else {
        title = "This folder is empty";
        sub = "Drop files here, or create something new.";
    }
    rect(dl, cx - D(36), cy - D(36), cx + D(36), cy + D(36), withAlpha(c.accentSoft, t), 22);
    icon(dl, ic, cx, cy, 36, withAlpha(c.accentText, t));
    float tw = textWidth(title, Weight::Semi, sz::title);
    textFit(dl, std::max(x0 + D(16), cx - tw * 0.5f), cy + D(52), x1 - x0 - D(32), withAlpha(c.text, t), title, Weight::Semi, sz::title);
    if (!sub.empty()) {
        float sw = textWidth(sub, Weight::Regular, sz::body);
        textFit(dl, std::max(x0 + D(16), cx - sw * 0.5f), cy + D(78), x1 - x0 - D(32), withAlpha(c.muted, t), sub);
    }
    float by = cy + D(110);
    if (search && p.search.text.empty() && p.search.error.empty() && p.search.kind == 0 && p.search.when == 0) {
        // Clickable examples + recent searches.
        struct Ex {
            const char* label;
            const char* add;
        } ex[] = {{"ext:pdf", "ext:pdf "}, {"size:>100mb", "size:>100mb "}, {"dm:week", "dm:week "}, {"*.png", "*.png"},
                  {"in:~/Downloads", "in:~/Downloads "}, {"report | invoice", "report | invoice"}, {"\"exact words\"", "\""}};
        float total = 0;
        for (auto& e : ex) total += chipWidth(e.label) + D(6);
        float x = std::max(x0 + D(16), cx - std::min(total, x1 - x0 - D(32)) * 0.5f);
        float rowStart = x;
        for (auto& e : ex) {
            float w = chipWidth(e.label);
            if (x + w > x1 - D(16)) {
                x = rowStart;
                by += D(34);
            }
            if (chip(e.label, x, by, e.label, false)) {
                p.search.text += (p.search.text.empty() || p.search.text.back() == ' ' ? "" : " ") + std::string(e.add);
                searchChanged(a, p);
                a.searchFocusReq = true;
            }
            x += w + D(6);
        }
        if (!a.settings.recentSearches.empty()) {
            by += D(46);
            text(dl, rowStart, by, c.muted, "Recent", Weight::Semi, sz::caption);
            by += D(20);
            float rx = rowStart;
            std::string cur;
            int n = 0;
            for (char ch : a.settings.recentSearches + "\x1f") {
                if (ch != '\x1f') {
                    cur.push_back(ch);
                    continue;
                }
                if (!cur.empty()) {
                    float w = chipWidth(cur.c_str(), Icon::History);
                    if (rx + w < x1 - D(16)) {
                        ImGui::PushID(n++);
                        if (chip("recent", rx, by, cur.c_str(), false, Icon::History)) {
                            p.search.text = cur;
                            searchChanged(a, p);
                        }
                        ImGui::PopID();
                        rx += w + D(6);
                    }
                }
                cur.clear();
            }
        }
    } else if (search && !p.search.waiting && p.search.error.empty()) {
        float x = cx - D(160);
        if (p.search.scope == 1 && button("everywhere", x, by, D(150), "Search everywhere", ButtonKind::Secondary, Icon::TravelExplore)) {
            p.search.scope = 0;
            searchChanged(a, p);
        }
        if (!p.search.contents && button("incontent", x + D(166), by, D(160), "Search in files", ButtonKind::Secondary, Icon::FindInPage)) {
            p.search.contents = true;
            searchChanged(a, p);
        }
    } else if (!search && p.error.empty() && p.path != kTrashUri) {
        float w1 = buttonWidth("New folder", Icon::CreateNewFolder), w2 = buttonWidth("Paste", Icon::ContentPaste);
        float x = cx - (w1 + w2 + D(10)) * 0.5f;
        if (button("emptynew", x, by, w1, "New folder", ButtonKind::Secondary, Icon::CreateNewFolder)) startNewFolder(a, p, false);
        if (button("emptypaste", x + w1 + D(10), by, w2, "Paste", ButtonKind::Secondary, Icon::ContentPaste)) paste(a, p);
    } else if (!p.error.empty() && !search) {
        float w1 = buttonWidth("Go up", Icon::ArrowUpward);
        if (button("errup", cx - w1 * 0.5f, by, w1, "Go up", ButtonKind::Secondary, Icon::ArrowUpward)) goUp(a, p);
    }
}

// Widest cell of a column, in dp (double-click on its edge, "Size to fit").
float fitWidth(const App& a, const Pane& p, Col col) {
    float w = textWidth(colLabel(p, col), Weight::Semi, sz::caption) + D(20);
    size_t n = std::min<size_t>(p.items.size(), 5000);
    for (size_t i = 0; i < n; ++i) w = std::max(w, textWidth(cellText(a, p, p.items[i], col), Weight::Regular, sz::body));
    if (col == Col::Name) w += D(20.0f * a.settings.zoom + 14);
    return std::clamp(w / gS + 4, 48.0f, 900.0f);
}

// Automatic widths become the widths on screen, so the edge being dragged stays under the pointer.
std::vector<ColSpec> frozenSpecs(const App& a, const Pane& p, const Cols& c) {
    std::vector<ColSpec> v = columnSpecs(a, p);
    v.resize(std::min(v.size(), c.boxes.size()));
    for (size_t i = 0; i < v.size(); ++i) v[i].width = (c.boxes[i].x1 - c.boxes[i].x0) / gS;
    return v;
}

void sortBy(App& a, Pane& p, Col col) {
    const ColDef& d = colDef(col);
    if (!p.search.active) {
        if (a.settings.sort == d.id) a.settings.sortDesc = !a.settings.sortDesc;
        else {
            a.settings.sort = d.id;
            a.settings.sortDesc = d.descFirst;
        }
        a.settings.save();
        applyView(a);
        return;
    }
    // Search results: a third click goes back to "best match first".
    SearchState& s = p.search;
    if (s.sort != d.id) {
        s.sort = d.id;
        s.sortDesc = d.descFirst;
    } else if (s.sortDesc == d.descFirst) {
        s.sortDesc = !s.sortDesc;
    } else if (!s.contents) {
        s.sort.clear();
    } else {
        s.sortDesc = d.descFirst;
    }
    if (s.contents) sortSearch(a, p);
    else searchChanged(a, p);  // the index sorts all matches, not only the ones shown
}

void drawHeader(App& a, Pane& p, int pane, const Cols& c, float x0, float y0, float x1, float h) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& pc = pal();
    ImGuiIO& io = ImGui::GetIO();
    hline(dl, x0, x1, y0 + h - D(1), pc.borderSoft);
    bool search = p.search.active;
    static struct {
        int pane = -1;
        Col col = Col::Name;
        float startX = 0, startW = 0;
        bool resizing = false, moving = false;
    } drag;
    bool overHeader = ImGui::IsMouseHoveringRect(ImVec2(x0, y0), ImVec2(x1, y0 + h)) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    ImGui::PushClipRect(ImVec2(x0, y0), ImVec2(x1, y0 + h), true);
    ImGui::PushID(pane);
    // Edges first: they lie on top of the labels.
    for (size_t i = 0; i < c.boxes.size(); ++i) {
        const ColBox& b = c.boxes[i];
        float ex = b.x1 + D(8);
        ImGui::PushID(int(i));
        ImGui::SetCursorScreenPos(ImVec2(ex - D(5), y0));
        ImGui::InvisibleButton("edge", ImVec2(D(10), h));
        bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
        if (ImGui::IsItemActivated()) {
            drag = {pane, b.col, io.MousePos.x, (b.x1 - b.x0) / gS, false, false};
        }
        if (act && drag.pane == pane && ImGui::IsMouseDragging(0, D(2))) {
            drag.resizing = true;
            std::vector<ColSpec> v = frozenSpecs(a, p, c);
            for (auto& s : v)
                if (s.col == drag.col) s.width = std::clamp(drag.startW + (io.MousePos.x - drag.startX) / gS, 48.0f, 2000.0f);
            setColumnSpecs(a, p, v);
        }
        if (hov && ImGui::IsMouseDoubleClicked(0)) {
            std::vector<ColSpec> v = frozenSpecs(a, p, c);
            v[i].width = fitWidth(a, p, b.col);
            setColumnSpecs(a, p, v);
            a.settings.save();
        }
        if (ImGui::IsItemDeactivated() && drag.resizing) {
            drag = {};
            a.settings.save();
        }
        if (hov || act) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (overHeader || act) rect(dl, ex - D(0.5f), y0 + D(7), ex + D(hov || act ? 1.5f : 0.5f), y0 + h - D(7), hov || act ? pc.accent : pc.border, 1);
        if (hov && !act) tooltip("Drag to resize, double-click to fit");
        ImGui::PopID();
    }
    size_t dropAt = c.boxes.size();
    p.headerBoxes.clear();
    for (auto& b : c.boxes) p.headerBoxes.push_back({float(b.col), b.x0, b.x1});
    p.headerY = y0 + h * 0.5f;
    for (size_t i = 0; i < c.boxes.size(); ++i) {
        const ColBox& b = c.boxes[i];
        const ColDef& d = colDef(b.col);
        const char* label = colLabel(p, b.col);
        bool sorted = search ? p.search.sort == d.id : a.settings.sort == d.id;
        bool desc = search ? p.search.sortDesc : a.settings.sortDesc;
        ImGui::PushID(d.id);
        ImGui::SetCursorScreenPos(ImVec2(b.x0 - D(8), y0));
        bool clicked = ImGui::InvisibleButton("hdr", ImVec2(b.x1 - b.x0 + D(16), h));
        bool hov = ImGui::IsItemHovered();
        bool longPress = longPressNow(a);
        if (ImGui::IsItemActivated()) drag = {pane, b.col, io.MousePos.x, 0, false, false};
        if (ImGui::IsItemActive() && drag.pane == pane && drag.col == b.col && ImGui::IsMouseDragging(0, D(6))) drag.moving = true;
        bool menu = longPress || (hov && ImGui::IsMouseClicked(1));
        if (hov && !drag.moving) {
            rect(dl, b.x0 - D(5), y0 + D(4), b.x1 + D(3), y0 + h - D(4), pc.hover, 6);
            handCursor();
        }
        bool held = drag.moving && drag.pane == pane && drag.col == b.col;
        float room = b.x1 - b.x0 - (sorted ? D(16) : 0);
        float tw = std::min(textWidth(label, Weight::Semi, sz::caption), std::max(0.0f, room));
        float tx = d.right ? b.x1 - tw - (sorted ? D(16) : 0) : b.x0;
        textMid(dl, tx, y0, y0 + h, withAlpha(sorted ? pc.text : pc.muted, held ? 0.35f : 1.0f), label, Weight::Semi, sz::caption, room);
        if (sorted) icon(dl, desc ? Icon::ExpandMore : Icon::ExpandLess, tx + tw + D(9), y0 + h * 0.5f, 14, pc.accentText);
        bool longEnded = gLongPressAt == io.MouseClickedTime[0];
        if (ImGui::IsItemDeactivated() && held) {
            // Dropped: put the column where the line was drawn.
            std::vector<ColSpec> v = columnSpecs(a, p);
            v.resize(std::min(v.size(), c.boxes.size()));
            size_t to = 0;
            for (auto& o : c.boxes) to += io.MousePos.x > (o.x0 + o.x1) * 0.5f;
            ColSpec me = v[i];
            v.erase(v.begin() + long(i));
            if (to > i) --to;
            if (to != i) {
                v.insert(v.begin() + long(std::min(to, v.size())), me);
                setColumnSpecs(a, p, v);
                a.settings.save();
            }
            drag = {};
        } else if (clicked && !held && !longEnded) {
            sortBy(a, p, b.col);
        }
        ImGui::PopID();
        if (menu) {
            a.menuPane = pane;
            a.columnMenu = int(b.col);
            openMenu("ctx_columns");
        }
    }
    // The empty part of the header has the menu too.
    if (overHeader && ImGui::IsMouseClicked(1) && !ImGui::IsAnyItemHovered()) {
        a.menuPane = pane;
        a.columnMenu = -1;
        openMenu("ctx_columns");
    }
    if (drag.moving && drag.pane == pane) {
        dropAt = 0;
        for (auto& o : c.boxes) dropAt += io.MousePos.x > (o.x0 + o.x1) * 0.5f;
        float lx = dropAt < c.boxes.size() ? c.boxes[dropAt].x0 - D(8) : c.right + D(8);
        rect(dl, lx - D(1), y0 + D(3), lx + D(1), y0 + h - D(3), pc.accent, 1);
        const char* label = colLabel(p, drag.col);
        float w = textWidth(label, Weight::Semi, sz::caption) + D(20), gx = io.MousePos.x + D(8);
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        rect(fg, gx, y0 + D(3), gx + w, y0 + h - D(3), pc.raised, 7);
        ui::frame(fg, gx, y0 + D(3), gx + w, y0 + h - D(3), pc.accent, 7);
        textMid(fg, gx + D(10), y0, y0 + h, pc.text, label, Weight::Semi, sz::caption);
        if (!ImGui::IsMouseDown(0)) drag = {};
    }
    if (search && !c.boxes.empty() && c.boxes[0].col == Col::Name) {
        SearchState& s = p.search;
        std::string info;
        if (s.contents) info = s.contentDone ? fsx::plural(s.total, "file", "files") + " contain it" : "Reading files… " + fsx::formatCount(s.contentScanned);
        else if (s.total) info = fsx::formatCount(s.total) + (s.fuzzy ? " close matches" : " matches") + "  ·  " + (s.ms < 1 ? "<1" : std::to_string(int(s.ms + 0.5))) + " ms";
        if (!info.empty()) {
            float iw = textWidth(info, Weight::Regular, sz::caption);
            float ix = c.boxes[0].x0 + textWidth("Name", Weight::Semi, sz::caption) + D(26);
            if (ix + iw < c.boxes[0].x1 - D(8)) textMid(dl, ix, y0, y0 + h, s.fuzzy ? pc.warn : pc.faint, info, Weight::Regular, sz::caption);
        }
    }
    ImGui::PopClipRect();
    if (a.menuPane == pane && beginMenu("ctx_columns", 230)) {
        if (a.columnMenu >= 0) {
            Col col = Col(a.columnMenu);
            menuHeader(colLabel(p, col));
            std::vector<ColSpec> v = frozenSpecs(a, p, c);
            size_t at = 0;
            while (at < v.size() && v[at].col != col) ++at;
            auto store = [&](std::vector<ColSpec> n) {
                setColumnSpecs(a, p, n);
                a.settings.save();
            };
            if (at < v.size()) {
                if (menuItem("Size to fit", Icon::UnfoldMore)) {
                    v[at].width = fitWidth(a, p, col);
                    store(v);
                }
                std::vector<ColSpec> keep = columnSpecs(a, p);  // moving keeps automatic widths automatic
                keep.resize(v.size());
                if (menuItem("Move left", Icon::ChevronLeft, nullptr, at > 0)) {
                    std::swap(keep[at], keep[at - 1]);
                    store(keep);
                }
                if (menuItem("Move right", Icon::ChevronRight, nullptr, at + 1 < v.size())) {
                    std::swap(keep[at], keep[at + 1]);
                    store(keep);
                }
            }
            menuSeparator();
        }
        columnMenuItems(a, p);
        if (menuItem("Size all to fit", Icon::UnfoldMore)) {
            std::vector<ColSpec> v = frozenSpecs(a, p, c);
            for (auto& s : v) s.width = fitWidth(a, p, s.col);
            setColumnSpecs(a, p, v);
            a.settings.save();
        }
        endMenu();
    }
    ImGui::PopID();
}

}  // namespace

// Checkable list of columns: header menu and the main menu.
void columnMenuItems(App& a, Pane& p) {
    menuHeader("Columns");
    std::vector<ColSpec> v = columnSpecs(a, p);
    for (auto& d : colDefs()) {
        if (!colAvailable(p, d.col)) continue;
        auto at = std::find_if(v.begin(), v.end(), [&](const ColSpec& s) { return s.col == d.col; });
        bool on = at != v.end();
        // The menu stays open, so several can be ticked in one go. The name can't be hidden.
        if (!menuItem(colLabel(p, d.col), Icon::None, nullptr, d.col != Col::Name, false, on, true)) continue;
        if (on) v.erase(at);
        else v.push_back({d.col, d.width});
        setColumnSpecs(a, p, v);
        a.settings.save();
        if (p.search.active) searchChanged(a, p);  // owner, permissions... are read when their column is shown
        break;
    }
    menuSeparator();
    bool fills = std::any_of(v.begin(), v.end(), [](const ColSpec& s) { return s.col == Col::Name && s.width <= 0; });
    if (menuItem("Name fills the window", Icon::None, nullptr, true, false, fills)) {
        for (auto& s : v)
            if (s.col == Col::Name) s.width = fills ? 280.0f : 0.0f;
        setColumnSpecs(a, p, v);
        a.settings.save();
    }
    if (menuItem("Reset columns", Icon::Refresh, nullptr, columnsCustomised(a, p))) resetColumns(a, p);
}

void drawPane(App& a, Tab& t, int index, float x0, float y0, float x1, float y1) {
    Pane& p = t.panes[index];
    const Palette& c = pal();
    bool activePane = !t.split || t.active == index;
    ImDrawList* rdl = ImGui::GetWindowDrawList();
    if (t.split) {
        rect(rdl, x0, y0, x1, y0 + D(2), activePane ? c.accent : c.borderSoft);
        y0 += D(2);
        if (index != t.active || !activePane) {
            // Small path label on the inactive pane so you know where it points.
        }
    }
    if (p.usage) {
        drawUsage(a, t, index, x0, y0, x1, y1);
        return;
    }
    ViewMode vm = p.search.active ? ViewMode::Details : viewMode(a);
    if (p.path == kTrashUri && vm != ViewMode::Grid) vm = ViewMode::Details;
    // Filter bar (Ctrl+I): narrows the visible items by name.
    if (p.filterOpen && !p.search.active) {
        InputOpts o;
        o.leading = Icon::FilterList;
        o.hint = "Filter this folder by name";
        o.clearButton = true;
        o.autofocus = true;
        o.hDp = 32;
        ImGui::PushID(index);
        InputResult r = textInput("filter", x0 + D(12), y0 + D(6), x1 - x0 - D(24), p.filter, o);
        ImGui::PopID();
        if (r.changed) reload(a, p);
        if (r.cancelled || (r.cleared && false)) {
            p.filter.clear();
            p.filterOpen = false;
            reload(a, p);
        }
        y0 += D(44);
    }
    bool details = vm == ViewMode::Details;
    float headerH = details && !narrow(a) ? D(30) : 0;
    float cy0 = y0 + headerH;

    float zoom = a.settings.zoom;
    bool snippets = p.search.active && p.search.contents;
    bool phone = narrow(a);
    float rowH = D((phone ? 46.0f : (snippets ? 50.0f : 32.0f)) * (phone ? 1.0f : zoom));
    float cellW = 0, cellH = rowH;
    int ncols = 1;
    float availW = x1 - x0 - D(16);
    if (vm == ViewMode::Grid) {
        cellW = D(phone ? 104.0f : 116.0f * zoom);
        cellH = D(phone ? 116.0f : 124.0f * zoom);
        ncols = std::max(1, int(availW / cellW));
        cellW = availW / ncols;
    } else if (vm == ViewMode::Compact) {
        cellW = std::max(D(210), std::min(D(300), availW / std::max(1, int(availW / D(240)))));
        ncols = std::max(1, int(availW / cellW));
        cellW = availW / ncols;
        cellH = D(30.0f * zoom);
    }
    size_t n = p.items.size();
    size_t nrows = vm == ViewMode::Details ? n : (n + size_t(ncols) - 1) / size_t(ncols);
    float contentH = float(nrows) * cellH + D(16);

    ImGui::SetCursorScreenPos(ImVec2(x0, cy0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, D(10));
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, D(5));
    char cid[32];
    std::snprintf(cid, sizeof cid, "##pane%d", index);
    bool sideways = headerH > 0 && layoutColumns(a, p, x0, x1).overflow;
    ImGui::BeginChild(cid, ImVec2(x1 - x0, y1 - cy0), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoNav | (sideways ? ImGuiWindowFlags_HorizontalScrollbar : 0));
    ImGui::PopStyleVar(3);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float scroll = ImGui::GetScrollY();
    if (!sideways) ImGui::SetScrollX(0);
    p.scrollX = sideways ? ImGui::GetScrollX() : 0;
    // On a phone the row is a name with a second line of details: only the name box counts.
    Cols cols = layoutColumns(a, p, x0 - p.scrollX, x1 - p.scrollX);
    ColBox nameBox = *cols.find(Col::Name);
    if (phone) nameBox = {Col::Name, x0 + D(14), x1 - D(24)};
    float rowX0 = x0 - p.scrollX + D(8), rowX1 = sideways ? cols.right + D(8) : x1 - D(14);
    float viewH = y1 - cy0 - (sideways ? D(10) : 0);
    ImVec2 origin = ImGui::GetCursorScreenPos();  // top of content (already scrolled)
    float top = origin.y;
    float left = x0 + D(8);

    bool showSkeleton = p.loading && p.items.empty() && a.now - p.shownAt > 0.12;
    if (n == 0 && !p.loading && !(p.search.active && p.search.waiting && false)) {
        ImGui::Dummy(ImVec2(x1 - x0 - D(12), viewH - D(4)));
        drawEmpty(a, p, x0, cy0 + scroll, x1, y1 + scroll);
    } else if (showSkeleton) {
        for (int i = 0; i < 9; ++i) {
            float y = top + D(8) + i * rowH;
            float sh = 0.5f + 0.5f * std::sin(float(a.now * 3.0) - i * 0.4f);
            rect(dl, left + D(10), y + rowH * 0.3f, left + D(30), y + rowH * 0.7f, withAlpha(c.surface2, 0.6f + 0.4f * sh), 4);
            rect(dl, left + D(42), y + rowH * 0.38f, left + D(42) + D(120 + (i * 37) % 140), y + rowH * 0.62f, withAlpha(c.surface2, 0.6f + 0.4f * sh), 4);
        }
        keepAnimating();
        ImGui::Dummy(ImVec2(1, contentH));
    } else {
        ImGui::Dummy(ImVec2(sideways ? cols.right + D(14) - (x0 - p.scrollX) : x1 - x0 - D(12), contentH));
        // Scroll requests: restore remembered offset or keep the keyboard cursor visible.
        if (p.scrollTo >= 0 && !p.loading) {
            ImGui::SetScrollY(std::min(p.scrollTo, std::max(0.0f, contentH - viewH)));
            p.scrollTo = -1;
        }
        if (p.scrollToFocus && !p.focus.empty()) {
            for (size_t i = 0; i < n; ++i)
                if (p.items[i].path == p.focus) {
                    size_t row = vm == ViewMode::Details ? i : i / size_t(ncols);
                    float ry = float(row) * cellH;
                    if (ry < scroll) ImGui::SetScrollY(ry);
                    else if (ry + cellH > scroll + viewH - D(12)) ImGui::SetScrollY(ry + cellH - viewH + D(16));
                }
            p.scrollToFocus = false;
        }
        p.scrollMemory[p.path] = scroll;
        size_t firstRow = size_t(std::max(0.0f, (scroll - D(8)) / cellH));
        size_t lastRow = size_t((scroll + viewH) / cellH) + 1;
        float fade = float((a.now - p.shownAt) / 0.22);
        if (fade < 1.4f) keepAnimating();
        ImGuiIO& io = ImGui::GetIO();
        for (size_t row = firstRow; row <= lastRow && row < nrows; ++row) {
            for (int col = 0; col < (vm == ViewMode::Details ? 1 : ncols); ++col) {
                size_t i = vm == ViewMode::Details ? row : row * size_t(ncols) + size_t(col);
                if (i >= n) break;
                const Item& it = p.items[i];
                float rx0 = vm == ViewMode::Details ? rowX0 : left + col * cellW;
                float ry0 = top + D(8) + float(row) * cellH;
                float rx1 = vm == ViewMode::Details ? rowX1 : rx0 + cellW - D(4);
                float ry1 = ry0 + cellH - D(2);
                // Entrance: rows slide up and fade in, staggered.
                float e = std::clamp(fade * 1.6f - float(std::min<size_t>(row - firstRow, 14)) * 0.06f, 0.0f, 1.0f);
                float ease = easeOutCubic(e);
                float dy = (1.0f - ease) * D(6);
                ry0 += dy;
                ry1 += dy;
                ImGui::PushID(int(i));
                RowHit h = rowButton(a, "row", rx0, ry0, rx1 - rx0, ry1 - ry0);
                if (a.selftest) a.rowRects[it.path] = {rx0, ry0, rx1, ry1};
                drawRowBackground(a, p, dl, it, rx0, ry0, rx1, ry1, h.hovered, activePane);
                ImU32 tc = withAlpha(it.hidden ? c.text2 : c.text, ease);
                ImU32 mc = withAlpha(c.muted, ease);
                bool renaming = p.renaming == it.path;
                if (vm == ViewMode::Details) {
                    float is = D((phone ? 26.0f : 20.0f) * (phone ? 1.0f : zoom));
                    float ix = nameBox.x0 + is * 0.5f;
                    float icy = snippets ? ry0 + D(16) : (ry0 + ry1) * 0.5f;
                    drawIconFor(a, dl, it, ix, icy, is, zoom >= 1.6f);
                    float nx = nameBox.x0 + is + D(10);
                    float nameMax = nameBox.x1 - nx;
                    float ly = snippets ? ry0 + D(6) : (phone ? ry0 + D(6) : (ry0 + ry1 - D(sz::body)) * 0.5f - D(1));
                    if (renaming) {
                        drawRename(a, p, nx - D(4), (snippets || phone ? ry0 + D(3) : ry0 + D(2)), nameMax + D(4), (snippets || phone ? D(26) : ry1 - ry0 - D(4)));
                    } else if (p.search.active && !p.search.words.empty()) {
                        textHighlighted(dl, nx, ly, nameMax, tc, c.accentText, it.name, p.search.words, Weight::Regular, sz::body);
                    } else {
                        textFit(dl, nx, ly, nameMax, tc, it.name, Weight::Regular, sz::body, true);
                    }
                    if (phone) {
                        std::string meta;
                        auto addMeta = [&](const std::string& part) {
                            if (!part.empty()) meta += (meta.empty() ? "" : "  ·  ") + part;
                        };
                        if (p.search.active) addMeta(fsx::tildePath(it.folder, a.home));
                        addMeta(cellText(a, p, it, Col::Size));
                        if (it.mtime) addMeta(fsx::formatDate(it.mtime, int64_t(std::time(nullptr))));
                        textFit(dl, nx, ry0 + D(25), nameMax, mc, meta, Weight::Regular, sz::caption, true);
                    }
                    if (snippets) {
                        std::string snip = (it.line ? std::to_string(it.line) + ": " : "") + it.snippet;
                        textHighlighted(dl, nx, ry0 + D(26), std::min(x1, rowX1) - D(8) - nx, mc, c.accentText, snip,
                                        p.search.words, Weight::Regular, sz::small);
                    }
                    if (!phone) {
                        float my = (snippets ? ry0 + D(6) : ly);
                        for (auto& b : cols.boxes) {
                            if (b.col == Col::Name || b.x1 < x0 || b.x0 > x1) continue;
                            std::string s = cellText(a, p, it, b.col);
                            float w = b.x1 - b.x0;
                            if (colDef(b.col).right) {
                                float sw = textWidth(s, Weight::Regular, sz::body);
                                if (sw < w) {
                                    text(dl, b.x1 - sw, my, mc, s);
                                    continue;
                                }
                            }
                            textFit(dl, b.x0, my, w, mc, s, Weight::Regular, sz::body, b.col == Col::Location);
                        }
                    }
                } else if (vm == ViewMode::Grid) {
                    float is = std::min(cellW, cellH) * 0.56f;
                    float icx = (rx0 + rx1) * 0.5f, icy = ry0 + D(8) + is * 0.5f;
                    drawIconFor(a, dl, it, icx, icy, is, true);
                    float ty = icy + is * 0.5f + D(8);
                    float tw = rx1 - rx0 - D(12);
                    if (renaming) {
                        drawRename(a, p, rx0 + D(2), ty - D(3), rx1 - rx0 - D(4), D(26));
                    } else {
                        auto lines = std::vector<std::string>{};
                        // Up to two centred lines, the second elided in the middle.
                        std::string s = it.name;
                        std::string l1 = elide(s, tw, Weight::Regular, sz::small, false);
                        if (l1 != s) {
                            size_t cut = l1.size() >= 3 ? l1.size() - 3 : 0;  // strip the ellipsis
                            std::string rest = s.substr(cut);
                            lines = {s.substr(0, cut), elide(rest, tw, Weight::Regular, sz::small, true)};
                        } else {
                            lines = {s};
                        }
                        for (size_t k = 0; k < lines.size(); ++k) {
                            float lw = textWidth(lines[k], Weight::Regular, sz::small);
                            text(dl, (rx0 + rx1 - lw) * 0.5f, ty + k * D(16), tc, lines[k], Weight::Regular, sz::small);
                        }
                    }
                } else {  // compact
                    float is = D(18 * zoom);
                    drawIconFor(a, dl, it, rx0 + D(8) + is * 0.5f, (ry0 + ry1) * 0.5f, is, false);
                    float nx = rx0 + D(14) + is;
                    if (renaming) drawRename(a, p, nx - D(4), ry0 + D(2), rx1 - nx, ry1 - ry0 - D(4));
                    else textMid(dl, nx, ry0, ry1, tc, it.name, Weight::Regular, sz::body, rx1 - nx - D(6));
                }
                if (!renaming) handleRow(a, p, index, it, h);
                if (h.hovered && !a.dragging.empty() == false && !renaming && it.link) tooltip(("Link: " + it.path).c_str());
                ImGui::PopID();
                (void)io;
            }
        }
    }
    // Empty space: click clears the selection, drag draws a selection rectangle, right click = folder menu.
    ImGuiIO& io = ImGui::GetIO();
    bool bgHover = ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered();
    static ImVec2 bandStart;
    static int bandPane = -1;
    static std::set<std::string> bandBase;
    if (bgHover && ImGui::IsMouseClicked(0)) {
        t.active = index;
        if (!p.renaming.empty()) commitRename(a, p);
        if (!io.KeyCtrl && !io.KeyShift) p.selected.clear();
        bandStart = ImVec2(io.MousePos.x, io.MousePos.y + scroll);
        bandPane = index;
        bandBase = p.selected;
    }
    // Long press on the empty part (touch) = right click there.
    static double bgPressAt = -1;
    bool bgLong = false;
    if (touchInput(a) && bandPane == index && ImGui::IsMouseDown(0) && !ImGui::IsMouseDragPastThreshold(0, D(8))) {
        if (io.MouseDownDuration[0] > 0.5f && bgPressAt != io.MouseClickedTime[0]) {
            bgPressAt = io.MouseClickedTime[0];
            bgLong = true;
        } else if (io.MouseDownDuration[0] < 0.5f) keepAnimating(nowSec() + 0.55);
    }
    if ((bgHover && ImGui::IsMouseClicked(1)) || bgLong) {
        t.active = index;
        p.selected.clear();
        a.pendingMenu = p.path == kTrashUri ? "trash_space" : (p.search.active ? "" : "space");
        a.menuTarget = p.path;
        a.menuPane = index;
    }
    if (bandPane == index && ImGui::IsMouseDown(0) && a.dragging.empty() && !touchInput(a) &&
        ImGui::IsMouseDragPastThreshold(0, D(4))) {
        ImVec2 cur(io.MousePos.x, io.MousePos.y + scroll);
        float bx0 = std::min(bandStart.x, cur.x), bx1 = std::max(bandStart.x, cur.x);
        float by0 = std::min(bandStart.y, cur.y), by1 = std::max(bandStart.y, cur.y);
        rect(dl, bx0, by0 - scroll, bx1, by1 - scroll, withAlpha(c.accent, 0.12f), 4);
        ui::frame(dl, bx0, by0 - scroll, bx1, by1 - scroll, withAlpha(c.accent, 0.7f), 4, 1);
        p.selected = bandBase;
        for (size_t i = 0; i < n; ++i) {
            size_t row = vm == ViewMode::Details ? i : i / size_t(ncols);
            int col = vm == ViewMode::Details ? 0 : int(i % size_t(ncols));
            float rx0 = vm == ViewMode::Details ? nameBox.x0 : left + col * cellW;
            float rx1 = vm == ViewMode::Details ? nameBox.x1 : rx0 + cellW;
            float ry0 = top + scroll + D(8) + float(row) * cellH, ry1 = ry0 + cellH;
            if (rx1 > bx0 && rx0 < bx1 && ry1 > by0 && ry0 < by1) p.selected.insert(p.items[i].path);
        }
        // Auto-scroll near the edges.
        if (io.MousePos.y > y1 - D(24)) ImGui::SetScrollY(scroll + D(12));
        if (io.MousePos.y < cy0 + D(24)) ImGui::SetScrollY(scroll - D(12));
        keepAnimating();
    }
    if (bandPane == index && ImGui::IsMouseReleased(0)) bandPane = -1;
    // Dropping on the empty part of another pane moves into that pane's folder.
    if (!a.dragging.empty() && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && a.dropTarget.empty() &&
        a.dragging != p.path && !p.search.active)
        a.dropTarget = p.path;
    // Ctrl+wheel zooms icons.
    if (ImGui::IsWindowHovered() && io.KeyCtrl && io.MouseWheel != 0) {
        a.settings.zoom = std::clamp(a.settings.zoom + io.MouseWheel * 0.1f, 0.7f, 2.5f);
        io.MouseWheel = 0;
    }
    // Touch: drag to scroll.
    if (touchInput(a) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseDragging(0)) {
        ImGui::SetScrollY(scroll - io.MouseDelta.y);
        if (sideways) ImGui::SetScrollX(p.scrollX - io.MouseDelta.x);
    }
    ImGui::EndChild();
    if (headerH > 0) drawHeader(a, p, index, cols, x0, y0, x1, headerH);

    // Keyboard for the active pane.
    if (activePane && a.placeCursor < 0 && !a.placeEnter && !io.WantTextInput && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
        p.renaming.empty()) {
        int step = vm == ViewMode::Details ? 1 : ncols;
        int page = std::max(1, int(viewH / cellH) - 1) * (vm == ViewMode::Details ? 1 : ncols);
        bool shift = io.KeyShift, alt = io.KeyAlt, ctrl = io.KeyCtrl;
        if (!alt) {
            const std::string focusWas = p.focus;
            if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) moveFocus(p, step, shift, !ctrl || shift);
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) moveFocus(p, -step, shift, !ctrl || shift);
            if (vm != ViewMode::Details && ImGui::IsKeyPressed(ImGuiKey_RightArrow)) moveFocus(p, 1, shift, !ctrl || shift);
            if (vm != ViewMode::Details && ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) moveFocus(p, -1, shift, !ctrl || shift);
            if (!ctrl && ImGui::IsKeyPressed(ImGuiKey_PageDown)) moveFocus(p, page, shift, !ctrl || shift);
            if (!ctrl && ImGui::IsKeyPressed(ImGuiKey_PageUp)) moveFocus(p, -page, shift, !ctrl || shift);
            if (ImGui::IsKeyPressed(ImGuiKey_Home)) moveFocus(p, -int(n), shift, !ctrl || shift);
            if (ImGui::IsKeyPressed(ImGuiKey_End)) moveFocus(p, int(n), shift, !ctrl || shift);
            const std::string focusNow = p.focus;
            if (focusNow != focusWas) a.keyCursor = ctrl && !shift;
            // Ctrl+Space ticks the item under the cursor; Space alone selects it.
            if (ImGui::IsKeyPressed(ImGuiKey_Space, false) && !p.focus.empty() && (ctrl || p.typeAhead.empty() || a.now - p.typeAheadAt > 0.9)) {
                if (ctrl && p.selected.count(p.focus)) p.selected.erase(p.focus);
                else p.selected.insert(p.focus);
                p.anchor = p.focus;
                p.typeAhead.clear();
            }
        }
        if (((ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) && !alt) ||
            (alt && !ctrl && ImGui::IsKeyPressed(ImGuiKey_DownArrow, false))) {
            auto sel = selectedItems(p);
            if (shift && sel.size() == 1 && sel[0]->dir) {
                newWindow(a, sel[0]->path);
            } else if (sel.size() == 1) {
                Item copy = *sel[0];
                openItem(a, p, copy, ctrl);
            } else if (sel.size() > 1 && sel.size() <= 12) {
                for (auto* it : sel)
                    if (!it->dir) openItem(a, p, *it);
            }
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Menu) || (shift && ImGui::IsKeyPressed(ImGuiKey_F10))) {
            a.pendingMenu = p.selected.empty() ? (p.path == kTrashUri ? "trash_space" : "space") : (p.path == kTrashUri ? "trash_item" : "item");
            a.menuTarget = p.selected.empty() ? p.path : *p.selected.begin();
            a.menuPane = index;
        }
        // Type-ahead: typing letters jumps to the first matching name.
        // (Key events, not text input: SDL only sends text while a text field has focus.)
        if (!ctrl && !alt) {
            std::string typed;
            for (int k = ImGuiKey_A; k <= ImGuiKey_Z; ++k)
                if (ImGui::IsKeyPressed(ImGuiKey(k), false)) typed.push_back(char('a' + (k - ImGuiKey_A)));
            for (int k = ImGuiKey_0; k <= ImGuiKey_9; ++k)
                if (ImGui::IsKeyPressed(ImGuiKey(k), false) && !shift) typed.push_back(char('0' + (k - ImGuiKey_0)));
            if (ImGui::IsKeyPressed(ImGuiKey_Period, false)) typed.push_back('.');
            if (ImGui::IsKeyPressed(ImGuiKey_Minus, false)) typed.push_back(shift ? '_' : '-');
            if (ImGui::IsKeyPressed(ImGuiKey_Space, false) && !p.typeAhead.empty() && a.now - p.typeAheadAt < 0.9) typed.push_back(' ');
            for (char ch : typed) {
                if (a.now - p.typeAheadAt > 0.9) p.typeAhead.clear();
                p.typeAhead.push_back(ch);
                p.typeAheadAt = a.now;
            }
            if (!typed.empty() && p.loading) p.typeAheadPending = true;
            bool retry = p.typeAheadPending && !p.loading && a.now - p.typeAheadAt < 2.0;
            if (!p.loading) p.typeAheadPending = false;
            if (!typed.empty() || retry) {
                if (typed.empty()) typed = p.typeAhead;
                auto jump = [&](const std::string& prefix) {
                    for (auto& it : p.items) {
                        std::string nm = it.name;
                        for (char& cc : nm) cc = char(std::tolower((unsigned char)cc));
                        if (nm.rfind(prefix, 0) == 0) {
                            selectOnly(p, it.path);
                            p.scrollToFocus = true;
                            return true;
                        }
                    }
                    return false;
                };
                // No name starts with the whole run: start over from what was just typed (like Dolphin).
                if (!jump(p.typeAhead)) {
                    p.typeAhead = typed;
                    jump(p.typeAhead);
                }
            }
        } else {
            p.typeAhead.clear();  // a shortcut ends the run
        }
    }
}

// ---- context menus ----

void drawItemMenu(App& a) {
    if (!a.pendingMenu.empty()) {
        ImGui::OpenPopup(("ctx_" + a.pendingMenu).c_str());
        a.pendingMenu.clear();
    }
    Tab& t = a.tab();
    Pane& p = t.panes[std::clamp(a.menuPane, 0, 1)];
    auto sel = selectedItems(p);
    bool one = sel.size() == 1;
    bool anyDir = false, allArchives = !sel.empty();
    for (auto* it : sel) {
        anyDir |= it->dir;
        allArchives &= !it->dir && fsx::isArchive(it->name);
    }
    if (beginMenu("ctx_item", 240)) {
        if (one && sel[0]->dir) {
            if (menuItem("Open", Icon::FolderOpen, "Enter")) openItem(a, p, *sel[0]);
            if (menuItem("Open in new tab", Icon::Tab, "Ctrl+Enter")) openItem(a, p, *sel[0], true);
            if (menuItem("Open in new window", Icon::OpenInNew, "Shift+Enter")) newWindow(a, sel[0]->path);
        } else if (one) {
            if (menuItem("Open", Icon::OpenInNew, "Enter")) openItem(a, p, *sel[0]);
        }
        if (!anyDir || one) {
            if (menuItem("Open with…", Icon::OpenWith)) openWithDialog(a, selection(p));
        }
        if (p.search.active && one && menuItem("Show in folder", Icon::FolderOpen)) {
            std::string target = sel[0]->path, folder = sel[0]->folder;
            stopSearch(a, p);
            navigate(a, p, folder);
            p.selectAfterLoad = target;
        }
        menuSeparator();
        if (menuItem("Cut", Icon::ContentCut, "Ctrl+X")) copySelection(a, true);
        if (menuItem("Copy", Icon::ContentCopy, "Ctrl+C")) copySelection(a, false);
        if (one && sel[0]->dir && (!a.clipboard.empty() || SDL_HasClipboardData("text/uri-list")) && menuItem("Paste into folder", Icon::ContentPaste)) {
            Pane tmp;
            tmp.path = sel[0]->path;
            paste(a, tmp);
        }
        if (menuItem("Duplicate", Icon::CopyAll, "Ctrl+Shift+D")) duplicateSelection(a, p);
        if (menuItem("Create link", Icon::Link, "Ctrl+M")) linkSelection(a, p);
        if (menuItem(sel.size() > 1 ? "Rename all…" : "Rename", Icon::DriveFileRenameOutline, "F2")) startRename(a, p);
        menuSeparator();
        if (allArchives && menuItem("Extract here", Icon::Unarchive)) extractSelection(a, p);
        if (menuItem("Compress…", Icon::FolderZip)) startCompress(a, p);
        if (menuItem("Copy path", Icon::Link, "Ctrl+Shift+C")) copyPathToClipboard(a, p);
        if (one && sel[0]->dir && menuItem(fsx::isBookmarked(sel[0]->path) ? "Remove bookmark" : "Bookmark", Icon::BookmarkAdd, "Ctrl+D"))
            bookmarkToggle(a, sel[0]->path);
        if (one && sel[0]->dir && menuItem("Open terminal here", Icon::Terminal)) {
            std::string err;
            if (!fsx::openTerminal(sel[0]->path, err)) toast(a, err, "", nullptr, true);
        }
        if (one && sel[0]->dir && sel[0]->trashIndex < 0 && menuItem("Analyze disk usage", Icon::PieChart)) {
            std::string path = sel[0]->path;
            openUsage(a, p, path);
        }
        menuSeparator();
        if (menuItem("Move to Trash", Icon::Delete, "Del")) trashSelection(a, p);
        if (menuItem("Delete forever…", Icon::DeleteForever, "Shift+Del", true, true)) deleteSelectionForever(a, p, false);
        menuSeparator();
        if (menuItem("Properties", Icon::Info, "Alt+Enter")) openProperties(a, selection(p));
        endMenu();
    }
    if (beginMenu("ctx_space", 240)) {
        if (menuItem("New folder", Icon::CreateNewFolder, "Ctrl+Shift+N")) startNewFolder(a, p, false);
        if (menuItem("New file", Icon::NoteAdd, "Ctrl+Alt+N")) startNewFolder(a, p, true);
        if (menuItem("Paste", Icon::ContentPaste, "Ctrl+V")) paste(a, p);
        menuSeparator();
        if (menuItem("Select all", Icon::SelectAll, "Ctrl+A")) selectAll(p);
        if (menuItem("Filter by name", Icon::FilterList, "Ctrl+I")) {
            p.filterOpen = true;
            focusInput("filter");
        }
        if (menuSub("View", Icon::GridView)) {
            if (menuItem("Details", Icon::ViewList, "Ctrl+1", true, false, a.settings.view == "details")) a.settings.view = "details";
            if (menuItem("Icons", Icon::GridView, "Ctrl+2", true, false, a.settings.view == "grid")) a.settings.view = "grid";
            if (menuItem("Compact", Icon::ViewAgenda, "Ctrl+3", true, false, a.settings.view == "compact")) a.settings.view = "compact";
            menuSubEnd();
        }
        if (menuItem("Show hidden files", Icon::Visibility, "Ctrl+H", true, false, a.settings.showHidden)) {
            a.settings.showHidden = !a.settings.showHidden;
            applyView(a);
        }
        menuSeparator();
        if (menuItem("Open terminal here", Icon::Terminal, "F4")) openTerminalHere(a, p);
        if (menuItem("Disk usage", Icon::PieChart, "Ctrl+U")) openUsage(a, p, p.path);
        if (menuItem("Copy path", Icon::Link, "Ctrl+Shift+C")) copyPathToClipboard(a, p);
        if (menuItem(fsx::isBookmarked(p.path) ? "Remove bookmark" : "Bookmark this folder", Icon::BookmarkAdd, "Ctrl+D")) bookmarkToggle(a, p.path);
        if (menuItem("Properties", Icon::Info, "Alt+Enter")) openProperties(a, {p.path});
        endMenu();
    }
    if (beginMenu("ctx_trash_item", 220)) {
        if (menuItem("Restore", Icon::RestoreFromTrash)) restoreSelection(a, p);
        if (menuItem("Delete forever…", Icon::DeleteForever, "Del", true, true)) deleteSelectionForever(a, p, false);
        endMenu();
    }
    if (beginMenu("ctx_trash_space", 220)) {
        if (menuItem("Empty Trash…", Icon::DeleteForever, nullptr, !p.items.empty(), true)) a.dlg.emptyTrashOpen = true;
        endMenu();
    }
}

bool touchInput(const App& a) { return a.touch || ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen; }

}  // namespace app
