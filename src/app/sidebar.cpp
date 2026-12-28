// Left column: app title, places, bookmarks, drives (with usage and eject), index card.
#include <algorithm>
#include <cmath>

#include "app/ui.h"
#include "fs/fmt.h"
#include "fs/places.h"
#include "ui/fileicons.h"
#include "ui/widgets.h"

namespace app {

using namespace ui;
namespace fsx = burrow::fs;

namespace {

Icon placeIcon(const fsx::Place& p) {
    switch (p.kind) {
        case fsx::PlaceKind::Home: return Icon::Home;
        case fsx::PlaceKind::Desktop: return Icon::DesktopWindows;
        case fsx::PlaceKind::Documents: return Icon::Article;
        case fsx::PlaceKind::Downloads: return Icon::Download;
        case fsx::PlaceKind::Music: return Icon::MusicNote;
        case fsx::PlaceKind::Pictures: return Icon::Image;
        case fsx::PlaceKind::Videos: return Icon::Movie;
        case fsx::PlaceKind::Projects: return Icon::Code;
        case fsx::PlaceKind::Trash: return Icon::Delete;
        case fsx::PlaceKind::Root: return Icon::Computer;
        case fsx::PlaceKind::Bookmark: return Icon::Bookmark;
        case fsx::PlaceKind::Drive: return Icon::HardDrive;
        case fsx::PlaceKind::Removable: return Icon::Usb;
        case fsx::PlaceKind::Phone: return Icon::Smartphone;
    }
    return Icon::Folder;
}

// One sidebar row. Returns true when clicked.
bool placeRow(App& a, const char* id, float x0, float x1, float y, Icon ic, const std::string& label, bool current,
              const std::string& dropPath, const std::string& badgeText = "", float usage = -1, bool dim = false) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& c = pal();
    float h = D(34);
    ImVec2 keep = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(x0, y));
    ImGui::PushID(id);
    bool clicked = ImGui::InvisibleButton("row", ImVec2(x1 - x0, h));
    bool hov = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    bool drop = !a.dragging.empty() && hov && !dropPath.empty();
    if (drop) a.dropTarget = dropPath;
    float hv = anim(ImGui::GetID("h"), hov ? 1.0f : 0.0f, 20.0f);
    float cv = anim(ImGui::GetID("c"), current ? 1.0f : 0.0f, 18.0f);
    if (cv > 0.01f) rect(dl, x0, y, x1, y + h, withAlpha(c.accentSoft, cv), 8);
    else if (hv > 0.01f) rect(dl, x0, y, x1, y + h, withAlpha(c.hover, hv * 1.6f), 8);
    if (drop) ui::frame(dl, x0, y, x1, y + h, c.accent, 8, 1.5f);
    if (cv > 0.5f) rect(dl, x0, y + D(9), x0 + D(3), y + h - D(9), c.accent, 2);
    ImU32 fg = current ? c.accentText : (dim ? c.muted : c.text2);
    icon(dl, ic, x0 + D(20), y + h * 0.5f, 19, current ? c.accentText : (dim ? c.faint : c.muted), current);
    float right = x1 - D(10);
    if (!badgeText.empty()) {
        float bw = textWidth(badgeText, Weight::Semi, sz::caption) + D(12);
        badge(dl, right - bw, y + (h - D(18)) * 0.5f, badgeText, c.surface2, c.muted);
        right -= bw + D(6);
    }
    float tx = x0 + D(40);
    if (usage >= 0) {
        textFit(dl, tx, y + D(4), right - tx, fg, label, current ? Weight::Semi : Weight::Regular, sz::body);
        float bx0 = tx, bx1 = right - D(4);
        dl->AddRectFilled(ImVec2(bx0, y + h - D(9)), ImVec2(bx1, y + h - D(6)), c.surface2, D(2));
        ImU32 uc = usage > 0.9f ? c.danger : usage > 0.75f ? c.warn : withAlpha(c.accent, 0.8f);
        dl->AddRectFilled(ImVec2(bx0, y + h - D(9)), ImVec2(bx0 + (bx1 - bx0) * std::clamp(usage, 0.0f, 1.0f), y + h - D(6)), uc, D(2));
    } else {
        textMid(dl, tx, y, y + h, fg, label, current ? Weight::Semi : Weight::Regular, sz::body, right - tx);
    }
    if (hov) handCursor();
    ImGui::PopID();
    ImGui::SetCursorScreenPos(keep);
    return clicked;
}

struct SideMenu {
    std::string path, label;
    bool bookmark = false, drive = false;
};

void section(ImDrawList* dl, float x, float& y, const char* title) {
    y += D(10);
    text(dl, x + D(12), y, pal().faint, title, Weight::Semi, sz::caption);
    y += D(22);
}

}  // namespace

void drawSidebar(App& a, float x0, float y0, float x1, float y1) {
    const Palette& c = pal();
    ImDrawList* root = ImGui::GetWindowDrawList();
    rect(root, x0, y0, x1, y1, c.sidebar);
    vline(root, x1 - D(1), y0, y1, c.borderSoft);
    // Brand row, aligned with the toolbar.
    float th = toolbarH();
    float bx = x0 + D(18);
    {
        // The app mark (same drawing as packaging/burrow.svg): a folder with a search lens.
        float t0 = y0 + th * 0.5f - D(14), s28 = D(28);
        rect(root, bx, t0, bx + s28, t0 + s28, c.dark ? rgb(0x2A2E36) : rgb(0x22252C), 8);
        float u = s28 / 128.0f;
        auto P = [&](float x, float y) { return ImVec2(bx + x * u, t0 + y * u); };
        root->AddRectFilled(P(24, 30), P(60, 46), mix(c.accent, rgb(0x000000), 0.3f), 8 * u);
        root->AddRectFilled(P(24, 36), P(104, 54), mix(c.accent, rgb(0x000000), 0.3f), 8 * u);
        root->AddRectFilled(P(24, 44), P(104, 98), c.accent, 8 * u);
        root->AddCircle(P(60, 70), 13 * u, rgb(0x2A1D12), 20, 6 * u);
        root->AddLine(P(69.5f, 79.5f), P(79.5f, 89.5f), rgb(0x2A1D12), 7 * u);
    }
    text(root, bx + D(38), y0 + th * 0.5f - D(9), c.text, "Burrow", Weight::Semi, sz::title);
    if (!narrow(a) && iconButton("hideside", x1 - D(42), y0 + (th - D(30)) * 0.5f, Icon::LeftPanelClose, "Hide sidebar", false, true, 30, 18, "F9"))
        a.settings.showSidebar = false;
    hline(root, x0, x1, y0 + th - D(1), c.borderSoft);

    ImGui::SetCursorScreenPos(ImVec2(x0, y0 + th));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, D(6));
    float cardH = D(74);
    ImGui::BeginChild("##sidebar", ImVec2(x1 - x0 - D(1), y1 - y0 - th - cardH), ImGuiChildFlags_None, ImGuiWindowFlags_NoNav);
    ImGui::PopStyleVar(2);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float rx0 = x0 + D(8), rx1 = x1 - D(10);
    float y = ImGui::GetCursorScreenPos().y + D(4);
    Pane& p = a.pane();
    a.placePaths.clear();
    // After each row: middle click or Ctrl+click opens a tab, and Ctrl+P's cursor is drawn.
    auto rowExtras = [&](const std::string& path, const std::string& label) {
        if (path.empty()) return false;
        a.placePaths.push_back(path);
        if (int(a.placePaths.size()) - 1 == a.placeCursor) {
            ui::frame(dl, rx0, y, rx1, y + D(34), c.accent, 8, 1.5f);
            if (ImGui::GetItemRectMin().y < ImGui::GetWindowPos().y || ImGui::GetItemRectMax().y > ImGui::GetWindowPos().y + ImGui::GetWindowHeight())
                ImGui::SetScrollHereY();
        }
        bool tab = ImGui::IsItemClicked(ImGuiMouseButton_Middle) || (ImGui::IsItemClicked(ImGuiMouseButton_Left) && ImGui::GetIO().KeyCtrl);
        if (tab) openInTab(a, path, label);
        return tab;
    };
    SideMenu sideMenu;  // set when a row is right-clicked this frame
    auto go = [&](const std::string& path) {
        navigate(a, p, path);
        a.drawerOpen = false;
    };
    section(dl, rx0, y, "PLACES");
    for (size_t i = 0; i < a.places.size(); ++i) {
        const fsx::Place& pl = a.places[i];
        bool cur = p.path == pl.path && !p.search.active;
        std::string badgeText = pl.kind == fsx::PlaceKind::Trash && a.trashCount ? std::to_string(a.trashCount) : "";
        ImGui::PushID(int(i));
        if (placeRow(a, "pl", rx0, rx1, y, placeIcon(pl), pl.label, cur, pl.path, badgeText) && !ImGui::GetIO().KeyCtrl) go(pl.path);
        rowExtras(pl.path, pl.label);
        if (pl.kind == fsx::PlaceKind::Trash && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            a.menuPane = a.tab().active;
            ImGui::OpenPopup("trash_side");
        } else if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            sideMenu = {pl.path, pl.label, false, false};
        }
        ImGui::PopID();
        y += D(36);
    }
    if (beginMenu("trash_side", 200)) {
        if (menuItem("Empty Trash…", Icon::DeleteForever, nullptr, a.trashCount > 0, true)) a.dlg.emptyTrashOpen = true;
        endMenu();
    }
    if (!a.bookmarks.empty()) {
        section(dl, rx0, y, "BOOKMARKS");
        for (size_t i = 0; i < a.bookmarks.size(); ++i) {
            const fsx::Place& b = a.bookmarks[i];
            ImGui::PushID(int(i) + 1000);
            if (placeRow(a, "bm", rx0, rx1, y, Icon::Bookmark, b.label, p.path == b.path, b.path, "", -1, !b.mounted) && !ImGui::GetIO().KeyCtrl) go(b.path);
            rowExtras(b.path, b.label);
            // Right click opens a menu; it used to remove the bookmark at once, with no way back.
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) sideMenu = {b.path, b.label, true, false};
            ImGui::PopID();
            y += D(36);
        }
    }
    if (!a.drives.empty()) {
        section(dl, rx0, y, "DRIVES");
        for (size_t i = 0; i < a.drives.size(); ++i) {
            const fsx::Place& d = a.drives[i];
            float usage = d.total ? 1.0f - float(double(d.free) / double(d.total)) : -1;
            std::string label = d.label;
            ImGui::PushID(int(i) + 2000);
            bool cur = !d.path.empty() && p.path == d.path;
            bool click = placeRow(a, "dr", rx0, rx1 - (d.removable && d.mounted ? D(30) : 0), y, d.removable ? Icon::Usb : Icon::HardDrive,
                                  label, cur, d.mounted ? d.path : "", "", d.mounted ? usage : -1, !d.mounted);
            if (d.mounted) {
                rowExtras(d.path, d.label);
                click &= !ImGui::GetIO().KeyCtrl;
            }
            if (d.mounted && ImGui::IsItemClicked(ImGuiMouseButton_Right)) sideMenu = {d.path, d.label, false, true};
            if (ImGui::IsItemHovered() && d.mounted)
                tooltip((fsx::formatBytes(d.free) + " free of " + fsx::formatBytes(d.total) + "  ·  " + d.fsType + "  ·  " + d.device).c_str());
            else if (ImGui::IsItemHovered()) tooltip(("Click to mount " + d.device).c_str());
            if (click) {
                if (d.mounted) go(d.path);
                else {
                    std::string mp, err;
                    if (fsx::mountDrive(d.device, mp, err)) {
                        refreshPlaces(a, true);
                        if (!mp.empty()) go(mp);
                    } else toast(a, "Could not mount: " + err, "", nullptr, true);
                }
            }
            if (d.removable && d.mounted) {
                if (iconButton("eject", rx1 - D(30), y + D(3), Icon::Eject, "Safely remove", false, true, 28, 18)) {
                    std::string err;
                    for (auto& t : a.tabs)
                        for (auto& pn : t.panes)
                            if (fsx::isUnderPath(pn.path, d.path)) navigate(a, pn, a.home);
                    if (fsx::ejectDrive(d.device, err)) toast(a, d.label + " can be unplugged now");
                    else toast(a, err, "", nullptr, true);
                    refreshPlaces(a, true);
                }
            }
            ImGui::PopID();
            y += D(36);
        }
    }
    ImGui::Dummy(ImVec2(1, y - ImGui::GetCursorScreenPos().y + D(8)));
    ImGui::EndChild();
    // Context menu of a place, bookmark or drive (opened in the sidebar's own ID scope).
    static SideMenu menuFor;
    if (!sideMenu.path.empty()) {
        menuFor = sideMenu;
        ImGui::OpenPopup("place_side");
    }
    if (beginMenu("place_side", 230)) {
        menuHeader(menuFor.label.c_str());
        if (menuItem("Open", Icon::FolderOpen)) go(menuFor.path);
        if (menuItem("Open in new tab", Icon::Tab, "Ctrl+click")) openInTab(a, menuFor.path, menuFor.label);
        if (menuItem("Open in new window", Icon::OpenInNew)) newWindow(a, menuFor.path);
        if (menuItem("Analyze disk usage", Icon::PieChart)) {
            openUsage(a, p, menuFor.path);
            a.drawerOpen = false;
        }
        if (menuItem("Properties", Icon::Info)) openProperties(a, {menuFor.path});
        if (menuFor.bookmark) {
            menuSeparator();
            if (menuItem("Remove bookmark", Icon::Delete)) bookmarkToggle(a, menuFor.path);
        }
        endMenu();
    }

    // Index card at the bottom: how big the index is and whether it is up to date.
    float cy0 = y1 - cardH;
    hline(root, x0, x1, cy0, c.borderSoft);
    float cx = x0 + D(14), cw = x1 - x0 - D(28);
    std::string l1 = "Search index", l2;
    ImU32 dot = c.ok;
    if (a.selftest) {
        l2 = "985,530 items  ·  44 MB";
    } else {
        burrow::EngineStatus st = a.searcher.status();
        if (!a.searcher.serviceUp()) {
            l2 = "Starting…";
            dot = c.warn;
        } else if (st.scanning) {
            l2 = "Indexing " + fsx::formatCount(st.scanned) + " items…";
            dot = c.warn;
        } else {
            l2 = fsx::formatCount(st.entries) + " items  ·  " + fsx::formatBytes(st.memoryBytes);
        }
    }
    ImGui::SetCursorScreenPos(ImVec2(x0 + D(8), cy0 + D(10)));
    bool click = ImGui::InvisibleButton("indexcard", ImVec2(x1 - x0 - D(16), cardH - D(20)));
    bool hov = ImGui::IsItemHovered();
    if (hov) {
        rect(root, x0 + D(8), cy0 + D(10), x1 - D(8), y1 - D(10), c.hover, 10);
        handCursor();
    }
    tooltip("Search index settings");
    root->AddCircleFilled(ImVec2(cx + D(5), cy0 + D(28)), D(4), dot);
    text(root, cx + D(16), cy0 + D(19), c.text2, l1, Weight::Semi, sz::small);
    textFit(root, cx + D(16), cy0 + D(38), cw - D(36), c.muted, l2, Weight::Regular, sz::caption);
    icon(root, Icon::Settings, x1 - D(26), cy0 + cardH * 0.5f, 18, hov ? c.text2 : c.faint);
    if (click) {
        a.dlg.settingsOpen = true;
        a.dlg.settingsTab = 2;
    }
}

}  // namespace app
