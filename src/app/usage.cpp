// Disk usage view (the WinDirStat idea, inside a pane): a size-sorted folder tree with share bars,
// space per file type, and a cushion treemap where every file is a block sized by its bytes.
// Click a block or a row to select it in both; double-click zooms; right-click / long press for
// actions (open, show in folder, Trash with Undo, delete, properties).
#include <SDL3/SDL.h>
#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <unordered_map>

#include "app/ui.h"
#include "fs/fmt.h"
#include "fs/launch.h"
#include "fs/mime.h"
#include "gfx/gl_api.h"
#include "imgui_internal.h"
#include "ui/fileicons.h"
#include "ui/widgets.h"

namespace app {

using namespace ui;
namespace fsx = burrow::fs;
using fsx::kNoNode;

UsageView::~UsageView() {
    if (tex) burrow::gl.DeleteTextures(1, &tex);
    if (scan) scan->cancel();
}

namespace {

// Distinct colours for the biggest file types (the legend); smaller types take their kind's colour.
const uint32_t kTypeColors[] = {0x4F8FE8, 0xF0913A, 0x55B562, 0xE35D6A, 0x9B7BE0, 0xE8C547,
                                0x3FBAC2, 0xE07BB8, 0xA2845E, 0x8FB843, 0x6C7BD8, 0xD9785A};
constexpr int kNamedTypes = int(sizeof kTypeColors / sizeof kTypeColors[0]);
constexpr uint32_t kFolderBlock = 0x7D838D;  // empty folders and "smaller items" blocks

bool ready(const UsageView& u) { return u.scan && u.scan->done && u.scan->error.empty(); }

uint32_t hexOf(ImU32 c) { return ((c >> IM_COL32_R_SHIFT) & 255) << 16 | ((c >> IM_COL32_G_SHIFT) & 255) << 8 | ((c >> IM_COL32_B_SHIFT) & 255); }

// First frame after the scan: tree expansion, colours, first selection (each only if not set yet).
void prepare(UsageView& u) {
    const fsx::DuTree& t = u.scan->tree;
    if (u.open.size() != t.nodes.size()) {
        u.open.assign(t.nodes.size(), 0);
        u.open[0] = 1;
    }
    u.extColor.resize(t.exts.size());
    for (size_t i = 0; i < t.exts.size(); ++i) {
        if (int(i) < kNamedTypes) {
            u.extColor[i] = kTypeColors[i];
        } else {
            ImU32 kc = kindColor(fsx::kindFor("x." + t.exts[i].ext, false));
            u.extColor[i] = hexOf(mix(kc, rgb(0x8A8F98), 0.45f));
        }
    }
    if (u.sel == kNoNode) u.sel = 0;
    u.prepared = true;
    u.rowsDirty = u.mapDirty = true;
}

void rebuildRows(UsageView& u) {
    const fsx::DuTree& t = u.scan->tree;
    u.rows.clear();
    std::vector<uint32_t> stack = {0};
    while (!stack.empty()) {
        uint32_t n = stack.back();
        stack.pop_back();
        if (t.nodes[n].removed) continue;
        u.rows.push_back(n);
        if (!u.open[n]) continue;
        for (uint32_t k = t.nodes[n].childCount; k-- > 0;) stack.push_back(t.child(n, k));
    }
    u.rowsDirty = false;
}

void reveal(UsageView& u, uint32_t n) {
    const fsx::DuTree& t = u.scan->tree;
    for (uint32_t c = t.nodes[n].parent; c != kNoNode; c = t.nodes[c].parent) u.open[c] = 1;
    u.rowsDirty = true;
    u.scrollToSel = true;
}

void select(UsageView& u, uint32_t n, bool revealIt) {
    u.sel = n;
    if (revealIt && n != kNoNode) reveal(u, n);
}

void setZoom(UsageView& u, uint32_t n) {
    const fsx::DuTree& t = u.scan->tree;
    if (n == kNoNode || n >= t.nodes.size()) return;
    if (!t.nodes[n].dir) n = t.nodes[n].parent;
    if (n == u.zoom) return;
    u.zoom = n;
    u.mapDirty = true;
}

bool isUnder(const fsx::DuTree& t, uint32_t n, uint32_t anc) {
    for (uint32_t c = n; c != kNoNode; c = t.nodes[c].parent)
        if (c == anc) return true;
    return false;
}

fsx::FileKind kindOf(const fsx::DuTree& t, uint32_t n) { return fsx::kindFor(t.name(n), t.nodes[n].dir); }

std::string extOf(const fsx::DuTree& t, uint32_t n) { return t.nodes[n].dir ? "" : fsx::extensionOf(t.name(n)); }

std::string typeName(const fsx::DuTree& t, int i) {
    const std::string& e = t.exts[size_t(i)].ext;
    return e.empty() ? "No extension" : "." + e;
}

// ---- actions ----

void openNode(App& a, Pane& p, UsageView& u, uint32_t n) {
    const fsx::DuTree& t = u.scan->tree;
    if (n == kNoNode) return;
    if (t.nodes[n].dir) {
        setZoom(u, n);
        u.open[n] = 1;
        u.rowsDirty = true;
        return;
    }
    std::string err, path = t.path(n);
    if (!fsx::openPath(path, false, err)) toast(a, err, "Open with…", [&a, path] { openWithDialog(a, {path}); }, true);
    (void)p;
}

void showInFolder(App& a, Pane& p, uint32_t n) {
    std::string path = p.usage->scan->tree.path(n);
    bool dir = p.usage->scan->tree.nodes[n].dir;
    std::string folder = n == 0 ? path : fsx::parentPath(path);
    closeUsage(a, p);
    navigate(a, p, folder);
    if (n != 0) p.selectAfterLoad = path;
    (void)dir;
}

void trashNode(App& a, UsageView& u, uint32_t n, bool forever) {
    if (n == kNoNode) return;
    if (n == 0) {
        toast(a, "Close the disk usage view to remove the scanned folder itself");
        return;
    }
    std::string path = u.scan->tree.path(n);
    if (forever) {
        a.dlg.deleteOpen = true;
        a.dlg.deleteItems = {path};
        a.dlg.deleteDirect = true;
    } else {
        a.jobs.start(fsx::JobKind::Trash, {path}, "");
    }
}

void copyPath(App& a, UsageView& u, uint32_t n) {
    std::string s = u.scan->tree.path(n);
    if (!a.selftest) SDL_SetClipboardText(s.c_str());
    toast(a, "Copied the path");
}

void rescan(App& a, Pane& p) {
    std::string root = p.usage->root;
    bool oneFs = p.usage->oneFs;
    openUsage(a, p, root);
    p.usage->oneFs = oneFs;
}

// ---- drawing ----

float headerH(const App& a) { return D(narrow(a) ? 52 : 58); }

// Long press on touch = right click (opens the menu once per press).
bool longPress(App& a, UsageView& u) {
    if (!touchInput(a) || !ImGui::IsItemActive()) return false;
    ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsMouseDragPastThreshold(0, D(8))) return false;
    if (io.MouseDownDuration[0] > 0.5f && u.pressAt != io.MouseClickedTime[0]) {
        u.pressAt = io.MouseClickedTime[0];
        return true;
    }
    if (io.MouseDownDuration[0] >= 0 && io.MouseDownDuration[0] < 0.5f) keepAnimating(nowSec() + 0.55);
    return false;
}

void drawHeader(App& a, Pane& p, UsageView& u, float x0, float y0, float x1) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& c = pal();
    float h = headerH(a);
    bool phone = narrow(a);
    float x = x0 + D(14);
    float bs = D(32);
    rect(dl, x, y0 + (h - bs) * 0.5f, x + bs, y0 + (h + bs) * 0.5f, c.accentSoft, 9);
    icon(dl, Icon::PieChart, x + bs * 0.5f, y0 + h * 0.5f, 19, c.accentText, true);
    x += bs + D(12);
    // Right-hand buttons.
    float rx = x1 - D(12) - D(32);
    float by = y0 + (h - D(32)) * 0.5f;
    if (iconButton("u_close", rx, by, Icon::Close, "Close disk usage", false, true, 32, 20, "Esc")) {
        closeUsage(a, p);
        return;
    }
    rx -= D(36);
    bool canRescan = u.scan && u.scan->done;
    if (iconButton("u_rescan", rx, by, Icon::Refresh, "Scan again", false, canRescan, 32, 20, "F5")) {
        rescan(a, p);
        return;
    }
    bool zoomed = ready(u) && u.zoom != 0;
    rx -= D(36);
    if (iconButton("u_zoomout", rx, by, Icon::ZoomOut, "Zoom out of the map", false, zoomed, 32, 20, "Backspace"))
        setZoom(u, u.scan->tree.nodes[u.zoom].parent);
    float textR = rx - D(10);
    // Title and where the map is.
    std::string title = "Disk usage";
    std::string sub = fsx::tildePath(u.root, a.home);
    if (ready(u)) {
        const fsx::DuTree& t = u.scan->tree;
        const fsx::DuNode& r = t.nodes[0];
        title += "  ·  " + fsx::formatBytes(r.size);
        if (!phone) title += "  ·  " + fsx::plural(r.files, "file", "files") + ", " + fsx::plural(r.folders, "folder", "folders");
        if (u.zoom != 0) sub = fsx::tildePath(t.path(u.zoom), a.home);
    }
    textFit(dl, x, y0 + h * 0.5f - D(17), textR - x, c.text, title, Weight::Semi, sz::body);
    if (ready(u) && u.zoom != 0) {
        // Breadcrumb of the zoom: each step zooms back out to it.
        const fsx::DuTree& t = u.scan->tree;
        std::vector<uint32_t> chain;
        for (uint32_t n = u.zoom; n != kNoNode; n = t.nodes[n].parent) chain.push_back(n);
        std::reverse(chain.begin(), chain.end());
        float cx = x, cy = y0 + h * 0.5f + D(2);
        size_t first = chain.size() > 4 ? chain.size() - 4 : 0;
        if (first > 0) {
            text(dl, cx, cy, c.muted, "…  ›", Weight::Regular, sz::small);
            cx += textWidth("…  › ", Weight::Regular, sz::small);
        }
        for (size_t i = first; i < chain.size(); ++i) {
            std::string nm = chain[i] == 0 ? fsx::tildePath(u.root, a.home) : t.name(chain[i]);
            nm = elide(nm, D(140), Weight::Regular, sz::small, true);
            float w = textWidth(nm, Weight::Regular, sz::small);
            if (cx + w > textR) break;
            bool last = i + 1 == chain.size();
            ImGui::PushID(int(i));
            ImGui::SetCursorScreenPos(ImVec2(cx - D(2), cy - D(2)));
            bool click = ImGui::InvisibleButton("crumb", ImVec2(w + D(4), D(18)));
            bool hov = ImGui::IsItemHovered();
            if (!last) handCursor();
            ImGui::PopID();
            if (hov && !last) rect(dl, cx - D(3), cy - D(2), cx + w + D(3), cy + D(16), c.hover, 4);
            text(dl, cx, cy, last ? c.text2 : (hov ? c.text : c.muted), nm, last ? Weight::Semi : Weight::Regular, sz::small);
            if (click && !last) setZoom(u, chain[i]);
            cx += w;
            if (!last) {
                text(dl, cx + D(5), cy, c.faint, "›", Weight::Regular, sz::small);
                cx += D(16);
            }
        }
    } else {
        std::string s = sub;
        if (ready(u) && !phone) {
            char secs[32];
            std::snprintf(secs, sizeof secs, "%.1f s", a.selftest ? 0.4 : u.scan->seconds);
            s += std::string("  ·  scanned in ") + secs;
            if (u.scan->tree.errors) s += "  ·  " + fsx::plural(u.scan->tree.errors, "folder", "folders") + " not readable";
        }
        textFit(dl, x, y0 + h * 0.5f + D(2), textR - x, c.muted, s, Weight::Regular, sz::small, true);
    }
    hline(dl, x0, x1, y0 + h - D(1), c.borderSoft);
}

void drawScanning(App& a, Pane& p, UsageView& u, float x0, float y0, float x1, float y1) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& c = pal();
    float cx = (x0 + x1) * 0.5f, w = std::min(D(380), x1 - x0 - D(40));
    float y = y0 + (y1 - y0) * 0.30f;
    if (!u.scan->error.empty()) {
        icon(dl, Icon::Error, cx, y, 40, c.danger);
        y += D(36);
        std::string e = u.scan->error;
        float tw = std::min(textWidth(e), w);
        textFit(dl, cx - tw * 0.5f, y, w, c.text2, e);
        y += D(34);
        float bw = buttonWidth("Close");
        if (button("u_err_close", cx - bw * 0.5f, y, bw, "Close")) closeUsage(a, p);
        return;
    }
    spinner(dl, cx, y, D(16), c.accent);
    y += D(34);
    std::string t1 = "Scanning " + fsx::tildePath(u.root, a.home) + "…";
    float tw = std::min(textWidth(t1, Weight::Semi, sz::title), w);
    textFit(dl, cx - tw * 0.5f, y, w, c.text, t1, Weight::Semi, sz::title, true);
    y += D(28);
    std::string t2 = fsx::formatCount(u.scan->files) + " files  ·  " + fsx::formatBytes(u.scan->bytes);
    float t2w = textWidth(t2, Weight::Regular, sz::small);
    text(dl, cx - t2w * 0.5f, y, c.text2, t2, Weight::Regular, sz::small);
    y += D(22);
    progressBar(dl, cx - w * 0.5f, y, cx + w * 0.5f, D(4), 0, true);
    y += D(14);
    std::string cur = fsx::tildePath(u.scan->current(), a.home);
    float cw = std::min(textWidth(cur, Weight::Regular, sz::caption), w);
    textFit(dl, cx - cw * 0.5f, y, w, c.muted, cur, Weight::Regular, sz::caption, true);
    y += D(30);
    float bw = buttonWidth("Stop", Icon::Close);
    if (button("u_stop", cx - bw * 0.5f, y, bw, "Stop", ButtonKind::Secondary, Icon::Close)) closeUsage(a, p);
    keepAnimating(nowSec() + 0.1);  // poll the scan
}

void colHeader(ImDrawList* dl, float x, float y0, float y1, const char* s, bool right = false, float w = 0) {
    const Palette& c = pal();
    float tw = textWidth(s, Weight::Semi, sz::caption);
    textMid(dl, right ? x + w - tw : x, y0, y1, c.muted, s, Weight::Semi, sz::caption);
}

struct TreeCols {
    float name0, name1, bar0, bar1, size1, files1, mod0, mod1;
    bool bar, files, mod;
};

TreeCols treeCols(float x0, float x1) {
    TreeCols k{};
    float w = x1 - x0;
    k.mod = w > D(640);
    k.files = w > D(520);
    k.bar = w > D(360);
    float r = x1 - D(14);
    if (k.mod) { k.mod1 = r; k.mod0 = r - D(84); r = k.mod0 - D(10); }
    if (k.files) { k.files1 = r; r -= D(64) + D(10); }
    k.size1 = r;
    r -= D(76) + D(12);
    if (k.bar) { k.bar1 = r; k.bar0 = r - D(116); r = k.bar0 - D(12); }
    k.name0 = x0 + D(10);
    k.name1 = r;
    return k;
}

// Opened from drawUsage's own ID scope (rows live in child windows, whose IDs differ).
void openMenuFor(App& a, UsageView& u, uint32_t n) {
    u.menuNode = n;
    u.sel = n;
    u.openMenuReq = true;
    (void)a;
}

void drawTree(App& a, Pane& p, UsageView& u, float x0, float y0, float x1, float y1, bool activePane) {
    const fsx::DuTree& t = u.scan->tree;
    ImDrawList* rdl = ImGui::GetWindowDrawList();
    const Palette& c = pal();
    bool phone = narrow(a);
    TreeCols k = treeCols(x0, x1);
    float hh = phone ? 0 : D(28);
    if (hh > 0) {
        colHeader(rdl, k.name0 + D(4), y0, y0 + hh, "Name");
        if (k.bar) colHeader(rdl, k.bar0, y0, y0 + hh, "Share of folder");
        colHeader(rdl, k.size1 - D(76), y0, y0 + hh, "Size", true, D(76));
        if (k.files) colHeader(rdl, k.files1 - D(64), y0, y0 + hh, "Files", true, D(64));
        if (k.mod) colHeader(rdl, k.mod0, y0, y0 + hh, "Modified");
        hline(rdl, x0, x1, y0 + hh - D(1), c.borderSoft);
    }
    if (u.rowsDirty) rebuildRows(u);
    float rowH = D(phone ? 44 : 30);
    ImGui::SetCursorScreenPos(ImVec2(x0, y0 + hh));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, D(10));
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, D(5));
    ImGui::BeginChild("##usetree", ImVec2(x1 - x0, y1 - y0 - hh), ImGuiChildFlags_None, ImGuiWindowFlags_NoNav);
    ImGui::PopStyleVar(3);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float scroll = ImGui::GetScrollY(), viewH = y1 - y0 - hh;
    float top = ImGui::GetCursorScreenPos().y;
    size_t n = u.rows.size();
    ImGui::Dummy(ImVec2(x1 - x0 - D(12), float(n) * rowH + D(8)));
    if (u.scrollToSel) {
        for (size_t i = 0; i < n; ++i)
            if (u.rows[i] == u.sel) {
                float ry = float(i) * rowH;
                if (ry < scroll) ImGui::SetScrollY(ry);
                else if (ry + rowH > scroll + viewH - D(8)) ImGui::SetScrollY(ry + rowH - viewH + D(12));
            }
        u.scrollToSel = false;
    }
    size_t first = size_t(std::max(0.0f, scroll / rowH)), last = size_t((scroll + viewH) / rowH) + 1;
    ImGuiIO& io = ImGui::GetIO();
    int64_t now = a.selftest ? 1797994800 : int64_t(std::time(nullptr));
    for (size_t i = first; i <= last && i < n; ++i) {
        uint32_t nd = u.rows[i];
        const fsx::DuNode& d = t.nodes[nd];
        float ry0 = top + D(2) + float(i) * rowH, ry1 = ry0 + rowH - D(2);
        float rx0 = x0 + D(6), rx1 = x1 - D(14);
        ImGui::PushID(int(i));
        ImGui::SetCursorScreenPos(ImVec2(rx0, ry0));
        ImGui::InvisibleButton("r", ImVec2(rx1 - rx0, ry1 - ry0), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        bool hov = ImGui::IsItemHovered();
        bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
        bool right = ImGui::IsItemClicked(ImGuiMouseButton_Right) || longPress(a, u);
        bool dbl = hov && ImGui::IsMouseDoubleClicked(0);
        int depth = t.depth(nd);
        float indent = D(phone ? 14.0f : 16.0f) * float(std::min(depth, 24));
        float twX = k.name0 + indent;
        bool hasKids = d.dir && d.childCount > 0;
        bool selRow = u.sel == nd;
        // Background first, then the content on top of it.
        if (selRow) rect(dl, rx0, ry0, rx1, ry1, activePane ? c.selected : withAlpha(c.selected, 0.6f), 7);
        else if (hov || u.hover == nd) rect(dl, rx0, ry0, rx1, ry1, c.hover, 7);
        float my = (ry0 + ry1) * 0.5f;
        if (hasKids) icon(dl, u.open[nd] ? Icon::ExpandMore : Icon::ChevronRight, twX + D(8), my, 18, c.muted);
        float ix = twX + D(26);
        drawFileIcon(dl, ix, my, D(phone ? 22 : 18), kindOf(t, nd), extOf(t, nd));
        float nx = ix + D(phone ? 18 : 15);
        std::string name = nd == 0 ? displayName(a, u.root) : t.name(nd);
        float nameMax = (phone ? rx1 - D(90) : k.name1) - nx;
        if (phone) {
            textFit(dl, nx, ry0 + D(5), nameMax, c.text, name, nd == 0 ? Weight::Semi : Weight::Regular, sz::body, true);
            std::string meta = d.dir ? fsx::plural(d.files, "file", "files") : fsx::formatDate(d.mtime, now);
            textFit(dl, nx, ry0 + D(24), nameMax, c.muted, meta, Weight::Regular, sz::caption, true);
            std::string bytes = fsx::formatBytes(d.size);
            float sw = textWidth(bytes, Weight::Semi, sz::small);
            text(dl, rx1 - D(10) - sw, ry0 + D(6), c.text2, bytes, Weight::Semi, sz::small);
            if (d.parent != kNoNode && t.nodes[d.parent].size) {
                float f = float(double(d.size) / double(t.nodes[d.parent].size));
                float bx1 = rx1 - D(10), bx0 = bx1 - D(64);
                rect(dl, bx0, ry0 + D(28), bx1, ry0 + D(32), c.surface2, 2);
                rect(dl, bx0, ry0 + D(28), bx0 + std::max(D(2), (bx1 - bx0) * f), ry0 + D(32), withAlpha(c.accent, 0.85f), 2);
            }
        } else {
            textMid(dl, nx, ry0, ry1, c.text, name, nd == 0 ? Weight::Semi : Weight::Regular, sz::body, nameMax);
            if (k.bar && d.parent != kNoNode) {
                uint64_t ps = t.nodes[d.parent].size;
                float f = ps ? float(double(d.size) / double(ps)) : 0;
                float bw = D(70);
                rect(dl, k.bar0, my - D(3), k.bar0 + bw, my + D(3), c.surface2, 3);
                if (f > 0) rect(dl, k.bar0, my - D(3), k.bar0 + std::max(D(2), bw * f), my + D(3), withAlpha(c.accent, 0.85f), 3);
                char pct[16];
                std::snprintf(pct, sizeof pct, f >= 0.0995f ? "%.0f %%" : "%.1f %%", double(f) * 100.0);
                float pw = textWidth(pct, Weight::Regular, sz::small);
                textMid(dl, k.bar1 - pw, ry0, ry1, c.muted, pct, Weight::Regular, sz::small);
            }
            std::string bytes = fsx::formatBytes(d.size);
            float sw = textWidth(bytes, Weight::Regular, sz::body);
            textMid(dl, k.size1 - sw, ry0, ry1, c.text2, bytes);
            if (k.files) {
                std::string fs = d.dir ? fsx::formatCount(d.files) : "";
                float fw = textWidth(fs, Weight::Regular, sz::small);
                textMid(dl, k.files1 - fw, ry0, ry1, c.muted, fs, Weight::Regular, sz::small);
            }
            if (k.mod && d.mtime) textMid(dl, k.mod0, ry0, ry1, c.muted, fsx::formatDate(d.mtime, now), Weight::Regular, sz::small, k.mod1 - k.mod0);
        }
        if (clicked) {
            bool onTwisty = hasKids && io.MousePos.x < twX + D(18);
            if (onTwisty || (a.touch && hasKids && u.sel == nd)) {
                u.open[nd] = !u.open[nd];
                u.rowsDirty = true;
            }
            select(u, nd, false);
            a.tab().active = (&p == &a.tab().panes[1]) ? 1 : 0;
        }
        if (dbl && !(hasKids && io.MousePos.x < twX + D(18))) {
            if (d.dir) {
                u.open[nd] = !u.open[nd];
                u.rowsDirty = true;
                setZoom(u, nd);
            } else {
                openNode(a, p, u, nd);
            }
        }
        if (right) openMenuFor(a, u, nd);
        if (hov && !phone && name.size() > 0 && textWidth(name) > nameMax) tooltip(name.c_str());
        ImGui::PopID();
    }
    if (touchInput(a) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseDragging(0))
        ImGui::SetScrollY(scroll - io.MouseDelta.y);
    ImGui::EndChild();
}

void drawTypes(App& a, UsageView& u, float x0, float y0, float x1, float y1) {
    const fsx::DuTree& t = u.scan->tree;
    ImDrawList* rdl = ImGui::GetWindowDrawList();
    const Palette& c = pal();
    bool phone = narrow(a);
    float hh = D(34);
    std::vector<int> order;
    for (int i = 0; i < int(t.exts.size()); ++i)
        if (t.exts[size_t(i)].files) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](int x, int y) { return t.exts[size_t(x)].bytes > t.exts[size_t(y)].bytes; });
    text(rdl, x0 + D(14), y0 + D(10), c.text2, "File types", Weight::Semi, sz::small);
    std::string cnt = fsx::formatCount(order.size());
    text(rdl, x0 + D(14) + textWidth("File types", Weight::Semi, sz::small) + D(8), y0 + D(10), c.faint, cnt, Weight::Regular, sz::small);
    if (u.type >= 0) {
        float bw = textWidth("Show all", Weight::Semi, sz::caption) + D(16);
        ImGui::SetCursorScreenPos(ImVec2(x1 - D(10) - bw, y0 + D(6)));
        bool click = ImGui::InvisibleButton("typesall", ImVec2(bw, D(22)));
        bool hov = ImGui::IsItemHovered();
        handCursor();
        rect(rdl, x1 - D(10) - bw, y0 + D(6), x1 - D(10), y0 + D(28), hov ? c.hover : c.surface2, 6);
        textMid(rdl, x1 - D(10) - bw + D(8), y0 + D(6), y0 + D(28), c.text2, "Show all", Weight::Semi, sz::caption);
        if (click) {
            u.type = -1;
            u.mapDirty = true;
        }
    }
    hline(rdl, x0, x1, y0 + hh - D(1), c.borderSoft);
    float rowH = D(phone ? 44 : 30);
    ImGui::SetCursorScreenPos(ImVec2(x0, y0 + hh));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, D(8));
    ImGui::BeginChild("##usetypes", ImVec2(x1 - x0, y1 - y0 - hh), ImGuiChildFlags_None, ImGuiWindowFlags_NoNav);
    ImGui::PopStyleVar(2);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float scroll = ImGui::GetScrollY(), viewH = y1 - y0 - hh;
    float top = ImGui::GetCursorScreenPos().y;
    ImGui::Dummy(ImVec2(x1 - x0 - D(12), float(order.size()) * rowH + D(8)));
    uint64_t total = std::max<uint64_t>(1, t.nodes[0].size);
    size_t first = size_t(std::max(0.0f, scroll / rowH)), last = size_t((scroll + viewH) / rowH) + 1;
    for (size_t r = first; r <= last && r < order.size(); ++r) {
        int ti = order[r];
        const fsx::DuExt& e = t.exts[size_t(ti)];
        float ry0 = top + D(2) + float(r) * rowH, ry1 = ry0 + rowH - D(2);
        float rx0 = x0 + D(6), rx1 = x1 - D(12);
        ImGui::PushID(ti);
        ImGui::SetCursorScreenPos(ImVec2(rx0, ry0));
        bool click = ImGui::InvisibleButton("t", ImVec2(rx1 - rx0, ry1 - ry0));
        bool hov = ImGui::IsItemHovered();
        handCursor();
        bool on = u.type == ti;
        if (on) rect(dl, rx0, ry0, rx1, ry1, c.accentSoft, 7);
        else if (hov) rect(dl, rx0, ry0, rx1, ry1, c.hover, 7);
        float my = (ry0 + ry1) * 0.5f;
        ImU32 col = rgb(u.extColor[size_t(ti)], (u.type < 0 || on) ? 1.0f : 0.35f);
        float sx = rx0 + D(10);
        dl->AddRectFilledMultiColor(ImVec2(sx, my - D(7)), ImVec2(sx + D(14), my + D(7)), mix(col, rgb(0xFFFFFF), 0.25f),
                                    col, mix(col, rgb(0x000000), 0.25f), col);
        float tx = sx + D(24);
        std::string nm = typeName(t, ti);
        float pctW = D(46), sizeW = D(72);
        float right = rx1 - D(8);
        char pct[16];
        double f = double(e.bytes) / double(total);
        std::snprintf(pct, sizeof pct, f >= 0.0995 ? "%.0f %%" : "%.1f %%", f * 100.0);
        float pw = textWidth(pct, Weight::Regular, sz::small);
        std::string bytes = fsx::formatBytes(e.bytes);
        float sw = textWidth(bytes, Weight::Regular, sz::small);
        if (phone) {
            textFit(dl, tx, ry0 + D(5), right - sizeW - tx, on ? c.accentText : c.text, nm, Weight::Semi, sz::body);
            std::string meta = std::string(fsx::kindLabel(fsx::kindFor("x." + e.ext, false))) + "  ·  " + fsx::plural(e.files, "file", "files");
            textFit(dl, tx, ry0 + D(24), right - sizeW - tx, c.muted, meta, Weight::Regular, sz::caption);
            text(dl, right - sw, ry0 + D(6), c.text2, bytes, Weight::Regular, sz::small);
            text(dl, right - pw, ry0 + D(24), c.muted, pct, Weight::Regular, sz::small);
        } else {
            textMid(dl, tx, ry0, ry1, on ? c.accentText : c.text, nm, Weight::Semi, sz::small, right - pctW - sizeW - tx - D(8));
            textMid(dl, right - pctW - D(8) - sw, ry0, ry1, c.text2, bytes, Weight::Regular, sz::small);
            textMid(dl, right - pw, ry0, ry1, c.muted, pct, Weight::Regular, sz::small);
            if (hov) {
                std::string tip = std::string(fsx::kindLabel(fsx::kindFor("x." + e.ext, false))) + "  ·  " +
                                  fsx::plural(e.files, "file", "files") + "  ·  click to show only these in the map";
                tooltip(tip.c_str());
            }
        }
        if (click) {
            u.type = on ? -1 : ti;
            u.mapDirty = true;
        }
        ImGui::PopID();
    }
    ImGuiIO& io = ImGui::GetIO();
    if (touchInput(a) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseDragging(0))
        ImGui::SetScrollY(scroll - io.MouseDelta.y);
    ImGui::EndChild();
}

struct ColorCtx {
    const UsageView* u;
    uint32_t bg;
};

uint32_t blockColor(const fsx::DuTree& t, uint32_t n, void* user) {
    const ColorCtx& cx = *static_cast<const ColorCtx*>(user);
    const fsx::DuNode& d = t.nodes[n];
    uint32_t col = d.dir ? kFolderBlock : (d.ext < cx.u->extColor.size() ? cx.u->extColor[d.ext] : kFolderBlock);
    bool dim = cx.u->type >= 0 && (d.dir || int(d.ext) != cx.u->type);
    if (!dim) return col;
    // Other types fade towards the background so the chosen one stands out.
    auto ch = [&](int s) { return uint32_t((((col >> s) & 255) * 30 + ((cx.bg >> s) & 255) * 70) / 100) << s; };
    return ch(16) | ch(8) | ch(0);
}

void renderMap(UsageView& u, int w, int h) {
    const fsx::DuTree& t = u.scan->tree;
    u.rects = fsx::layoutTreemap(t, u.zoom, 0, 0, float(w), float(h), 3.0f);
    std::vector<uint8_t> px(size_t(w) * size_t(h) * 4);
    ColorCtx cx{&u, hexOf(pal().bg)};
    fsx::renderCushions(t, u.rects, w, h, px.data(), blockColor, &cx, cx.bg);
    if (!u.tex) {
        burrow::gl.GenTextures(1, &u.tex);
        burrow::gl.BindTexture(GL_TEXTURE_2D, u.tex);
        burrow::gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        burrow::gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        burrow::gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        burrow::gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    burrow::gl.BindTexture(GL_TEXTURE_2D, u.tex);
    burrow::gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    burrow::gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    u.texW = w;
    u.texH = h;
    u.mapDirty = false;
}

int rectAt(const UsageView& u, float px, float py) {
    int hit = -1;
    for (size_t k = 0; k < u.rects.size(); ++k) {
        const auto& r = u.rects[k];
        if (px >= r.x0 && px < r.x1 && py >= r.y0 && py < r.y1) hit = int(k);  // deepest wins: children follow parents
    }
    return hit;
}

int rectOfNode(const UsageView& u, uint32_t n) {
    if (n == kNoNode) return -1;
    const fsx::DuTree& t = u.scan->tree;
    // The node's own block, or the nearest ancestor that is big enough to have one.
    for (uint32_t c = n; c != kNoNode; c = t.nodes[c].parent)
        for (size_t k = 0; k < u.rects.size(); ++k)
            if (u.rects[k].node == c) return int(k);
    return -1;
}

void drawMap(App& a, Pane& p, UsageView& u, float x0, float y0, float x1, float y1) {
    const fsx::DuTree& t = u.scan->tree;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& c = pal();
    float pad = D(10);
    float mx0 = std::floor(x0 + pad), my0 = std::floor(y0 + pad), mx1 = std::floor(x1 - pad), my1 = std::floor(y1 - pad);
    int w = std::max(1, int(mx1 - mx0)), h = std::max(1, int(my1 - my0));
    if (w < 8 || h < 8) return;
    if (w != u.texW || h != u.texH) {
        if (w != u.wantW || h != u.wantH) {
            u.wantW = w;
            u.wantH = h;
            u.sizeChangedAt = a.now;
        }
        // While a window or splitter is being dragged, stretch the old image; redraw once it settles.
        if (!u.tex || a.now - u.sizeChangedAt > 0.15 || a.selftest) u.mapDirty = true;
        else keepAnimating(nowSec() + 0.2);
    }
    if (u.mapDirty) renderMap(u, w, h);
    float sx = float(w) / float(std::max(1, u.texW)), sy = float(h) / float(std::max(1, u.texH));
    dl->AddImageRounded(ImTextureRef((ImTextureID)(intptr_t)u.tex), ImVec2(mx0, my0), ImVec2(mx1, my1), ImVec2(0, 0), ImVec2(1, 1),
                        IM_COL32_WHITE, D(8));
    ui::frame(dl, mx0, my0, mx1, my1, c.borderSoft, 8);
    ImGui::SetCursorScreenPos(ImVec2(mx0, my0));
    ImGui::SetNextItemAllowOverlap();  // the chips drawn on top of the map stay clickable
    ImGui::InvisibleButton("##map", ImVec2(mx1 - mx0, my1 - my0), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    bool hov = ImGui::IsItemHovered();
    ImGuiIO& io = ImGui::GetIO();
    auto toRect = [&](const fsx::TreemapRect& r, float grow) {
        return std::make_pair(ImVec2(mx0 + r.x0 * sx - grow, my0 + r.y0 * sy - grow), ImVec2(mx0 + r.x1 * sx + grow, my0 + r.y1 * sy + grow));
    };
    u.hover = kNoNode;
    int hk = hov ? rectAt(u, (io.MousePos.x - mx0) / sx, (io.MousePos.y - my0) / sy) : -1;
    dl->PushClipRect(ImVec2(mx0, my0), ImVec2(mx1, my1), true);
    int sk = rectOfNode(u, u.sel);
    if (sk >= 0 && u.rects[size_t(sk)].node != u.zoom) {
        auto [a0, a1] = toRect(u.rects[size_t(sk)], 0);
        dl->AddRect(ImVec2(a0.x + 1, a0.y + 1), ImVec2(a1.x - 1, a1.y - 1), rgb(0x000000, 0.55f), 0, 0, D(3.5f));
        dl->AddRect(ImVec2(a0.x + 1, a0.y + 1), ImVec2(a1.x - 1, a1.y - 1), rgb(0xFFFFFF), 0, 0, D(2));
    }
    if (hk >= 0) {
        const auto& r = u.rects[size_t(hk)];
        u.hover = r.node;
        auto [a0, a1] = toRect(r, 0);
        dl->AddRect(a0, a1, rgb(0xFFFFFF, 0.8f), 0, 0, D(1.2f));
        // Tooltip: name, size and where it is (a "smaller items" block names its folder).
        bool rest = rectOfNode(u, r.node) != hk;  // a second block of a folder = its smaller items
        std::string nm = r.node == 0 ? fsx::tildePath(u.root, a.home) : t.name(r.node);
        std::string tip = (rest ? "Smaller items in " + nm : nm) + "  ·  " + fsx::formatBytes(t.nodes[r.node].size);
        std::string where = fsx::tildePath(fsx::parentPath(t.path(r.node)), a.home);
        tooltip(tip.c_str(), r.node == 0 ? nullptr : where.c_str());
    }
    dl->PopClipRect();
    if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && hk >= 0) {
        uint32_t n = u.rects[size_t(hk)].node;
        select(u, n, true);
        a.tab().active = (&p == &a.tab().panes[1]) ? 1 : 0;
    }
    if (hov && ImGui::IsMouseDoubleClicked(0) && hk >= 0) {
        uint32_t n = u.rects[size_t(hk)].node;
        // Zoom one level towards what was clicked: the child of the current zoom that holds it.
        uint32_t step = n;
        while (step != kNoNode && t.nodes[step].parent != u.zoom && step != u.zoom) step = t.nodes[step].parent;
        if (step != kNoNode && step != u.zoom && t.nodes[step].dir) setZoom(u, step);
        else if (!t.nodes[n].dir) openNode(a, p, u, n);
    }
    if ((ImGui::IsItemClicked(ImGuiMouseButton_Right) || longPress(a, u)) && hk >= 0) openMenuFor(a, u, u.rects[size_t(hk)].node);
    // Type filter chip: says what the map shows and clears it in one tap.
    if (u.type >= 0 && u.type < int(t.exts.size())) {
        std::string label = "Only " + typeName(t, u.type) + "  ·  " + fsx::formatBytes(t.exts[size_t(u.type)].bytes);
        float cw = textWidth(label, Weight::Semi, sz::small) + D(54);
        float cx0 = mx0 + D(10), cy0 = my0 + D(10);
        shadow(dl, cx0, cy0, cx0 + cw, cy0 + D(32), 16, 10, 0.35f);
        rect(dl, cx0, cy0, cx0 + cw, cy0 + D(32), c.raised, 16);
        ImU32 col = rgb(u.extColor[size_t(u.type)]);
        dl->AddCircleFilled(ImVec2(cx0 + D(16), cy0 + D(16)), D(5), col);
        textMid(dl, cx0 + D(28), cy0, cy0 + D(32), c.text, label, Weight::Semi, sz::small);
        if (iconButton("u_typeclear", cx0 + cw - D(30), cy0 + D(3), Icon::Close, "Show every type", false, true, 26, 16)) {
            u.type = -1;
            u.mapDirty = true;
        }
    }
    if (u.stale) {
        const char* msg = "Files changed since this scan";
        float bw = textWidth(msg, Weight::Regular, sz::small) + buttonWidth("Scan again") + D(30);
        float bx = mx1 - bw - D(10), by = my0 + D(10);
        shadow(dl, bx, by, bx + bw, by + D(40), 8, 12, 0.4f);
        rect(dl, bx, by, bx + bw, by + D(40), c.raised, 8);
        icon(dl, Icon::Info, bx + D(16), by + D(20), 16, c.warn);
        textMid(dl, bx + D(30), by, by + D(40), c.text2, msg, Weight::Regular, sz::small);
        if (button("u_stale", bx + bw - buttonWidth("Scan again") - D(4), by + D(4), buttonWidth("Scan again"), "Scan again",
                   ButtonKind::Primary, Icon::None, true, 32))
            rescan(a, p);
    }
}

// Phone: what is selected on the map, with its actions one tap away (no hover there).
void drawSelCaption(App& a, Pane& p, UsageView& u, float x0, float y0, float x1, float y1) {
    const fsx::DuTree& t = u.scan->tree;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& c = pal();
    hline(dl, x0, x1, y0, c.borderSoft);
    uint32_t n = u.sel == kNoNode ? u.zoom : u.sel;
    if (n >= t.nodes.size()) return;
    const fsx::DuNode& d = t.nodes[n];
    float my = (y0 + y1) * 0.5f;
    drawFileIcon(dl, x0 + D(28), my, D(24), kindOf(t, n), extOf(t, n));
    std::string nm = n == 0 ? displayName(a, u.root) : t.name(n);
    float right = x1 - D(60);
    textFit(dl, x0 + D(50), y0 + D(9), right - x0 - D(50), c.text, nm, Weight::Semi, sz::body, true);
    std::string meta = fsx::formatBytes(d.size);
    if (d.parent != kNoNode && t.nodes[d.parent].size) {
        char pct[24];
        std::snprintf(pct, sizeof pct, "%.1f %% of its folder", 100.0 * double(d.size) / double(t.nodes[d.parent].size));
        meta += std::string("  ·  ") + pct;
    }
    textFit(dl, x0 + D(50), y0 + D(30), right - x0 - D(50), c.muted, meta, Weight::Regular, sz::small);
    if (iconButton("u_selmenu", x1 - D(54), my - D(22), Icon::MoreVert, "Actions", false, true, 44, 22)) openMenuFor(a, u, n);
    (void)p;
}

void drawMenu(App& a, Pane& p, UsageView& u) {
    if (!beginMenu("ctx_usage", 250)) return;
    const fsx::DuTree& t = u.scan->tree;
    uint32_t n = u.menuNode;
    if (n == kNoNode || n >= t.nodes.size() || t.nodes[n].removed) {
        endMenu();
        return;
    }
    bool dir = t.nodes[n].dir;
    menuHeader(elide(n == 0 ? fsx::tildePath(u.root, a.home) : std::string(t.name(n)), D(220), Weight::Semi, sz::caption, true).c_str());
    if (dir) {
        if (menuItem("Zoom in", Icon::ZoomIn, "Enter", n != u.zoom)) setZoom(u, n);
        if (menuItem("Open folder", Icon::FolderOpen)) {
            std::string path = t.path(n);
            closeUsage(a, p);
            navigate(a, p, path);
            endMenu();
            return;
        }
        if (menuItem("Open in new tab", Icon::Tab)) {
            int keep = a.activeTab;
            newTab(a, t.path(n));
            a.activeTab = keep;
            toast(a, "Opened " + std::string(n == 0 ? "the folder" : t.name(n)) + " in a new tab");
        }
    } else {
        if (menuItem("Open", Icon::OpenInNew, "Enter")) openNode(a, p, u, n);
        if (menuItem("Open with…", Icon::OpenWith)) openWithDialog(a, {t.path(n)});
    }
    if (n != 0 && menuItem("Show in folder", Icon::FolderOpen)) {
        showInFolder(a, p, n);
        endMenu();
        return;
    }
    menuSeparator();
    if (menuItem("Copy path", Icon::Link)) copyPath(a, u, n);
    if (dir && menuItem("Open terminal here", Icon::Terminal)) {
        std::string err;
        if (!fsx::openTerminal(t.path(n), err)) toast(a, err, "", nullptr, true);
    }
    menuSeparator();
    if (menuItem("Move to Trash", Icon::Delete, "Del", n != 0)) trashNode(a, u, n, false);
    if (menuItem("Delete forever…", Icon::DeleteForever, "Shift+Del", n != 0, true)) trashNode(a, u, n, true);
    menuSeparator();
    if (menuItem("Properties", Icon::Info, "Alt+Enter")) openProperties(a, {t.path(n)});
    endMenu();
}

}  // namespace

// ---- public ----

void openUsage(App& a, Pane& p, const std::string& folder0) {
    if (folder0 == kTrashUri || folder0.empty()) {
        toast(a, "Disk usage works on folders and drives, not the Trash");
        return;
    }
    std::string folder = fsx::normalizePath(folder0, a.home);
    if (!fsx::isDirectory(folder)) {
        toast(a, "Can't open " + fsx::tildePath(folder, a.home), "", nullptr, true);
        return;
    }
    if (p.search.active) stopSearch(a, p);
    if (p.path != folder) navigate(a, p, folder);
    bool oneFs = p.usage ? p.usage->oneFs : true;
    p.usage = std::make_shared<UsageView>();
    p.usage->root = folder;
    p.usage->oneFs = oneFs;
    fsx::DuOptions o;
    o.oneFileSystem = oneFs;
    p.usage->scan = fsx::DuScan::start(folder, o);
    if (a.selftest) p.usage->scan->wait();
    p.renaming.clear();
    a.pathEditing = false;
}

void closeUsage(App& a, Pane& p) {
    p.usage.reset();
    (void)a;
}

void usageJobFinished(App& a, const fsx::Job& j) {
    for (auto& tb : a.tabs)
        for (auto& p : tb.panes) {
            if (!p.usage || !ready(*p.usage)) continue;
            UsageView& u = *p.usage;
            fsx::DuTree& t = u.scan->tree;
            bool touched = false, tracked = false;
            for (auto& s : j.sources) touched |= fsx::isUnderPath(s, u.root) || s == u.root;
            touched |= !j.dest.empty() && (fsx::isUnderPath(j.dest, u.root) || j.dest == u.root);
            if (j.kind == fsx::JobKind::Trash || j.kind == fsx::JobKind::Delete) {
                for (auto& s : j.sources) {
                    struct stat st;
                    if (lstat(s.c_str(), &st) == 0) continue;  // still there (failed or skipped)
                    uint32_t n = t.find(s);
                    if (n == kNoNode || n == 0) continue;
                    uint32_t parent = t.nodes[n].parent;
                    if (u.sel != kNoNode && isUnder(t, u.sel, n)) u.sel = parent;
                    if (isUnder(t, u.zoom, n)) u.zoom = parent;
                    t.remove(n);
                    tracked = true;
                }
                if (tracked) u.rowsDirty = u.mapDirty = true;
                if (touched && !tracked) u.stale = true;
            } else if (touched) {
                u.stale = true;  // copies, moves, restores, archives: sizes changed in ways we don't patch
            }
        }
}

bool usageShortcuts(App& a, Pane& p) {
    if (!p.usage) return false;
    UsageView& u = *p.usage;
    ImGuiIO& io = ImGui::GetIO();
    auto key = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
    auto keyR = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, true); };
    bool ctrl = io.KeyCtrl, shift = io.KeyShift, alt = io.KeyAlt;
    if (key(ImGuiKey_Escape)) {
        closeUsage(a, p);
        return true;
    }
    if (!ready(u) || !u.prepared) return false;
    const fsx::DuTree& t = u.scan->tree;
    bool back = (alt && key(ImGuiKey_UpArrow)) || key(ImGuiKey_Backspace) || keyR(ImGuiKey_MouseX1);
    if (back) {
        if (u.zoom != 0) setZoom(u, t.nodes[u.zoom].parent);
        else closeUsage(a, p);
        return true;
    }
    if (key(ImGuiKey_F5) || (ctrl && key(ImGuiKey_R))) {
        rescan(a, p);
        return true;
    }
    if (u.rowsDirty) rebuildRows(u);
    int idx = -1;
    for (size_t i = 0; i < u.rows.size(); ++i)
        if (u.rows[i] == u.sel) idx = int(i);
    auto moveTo = [&](int i) {
        if (u.rows.empty()) return;
        i = std::clamp(i, 0, int(u.rows.size()) - 1);
        u.sel = u.rows[size_t(i)];
        u.scrollToSel = true;
    };
    int page = 12;
    if (!alt && !ctrl) {
        if (keyR(ImGuiKey_DownArrow)) { moveTo(idx + 1); return true; }
        if (keyR(ImGuiKey_UpArrow)) { moveTo(idx < 0 ? 0 : idx - 1); return true; }
        if (keyR(ImGuiKey_PageDown)) { moveTo(idx + page); return true; }
        if (keyR(ImGuiKey_PageUp)) { moveTo(idx - page); return true; }
        if (key(ImGuiKey_Home)) { moveTo(0); return true; }
        if (key(ImGuiKey_End)) { moveTo(int(u.rows.size()) - 1); return true; }
    }
    uint32_t s = u.sel;
    if (s == kNoNode || s >= t.nodes.size() || t.nodes[s].removed) return false;
    const fsx::DuNode& d = t.nodes[s];
    if (keyR(ImGuiKey_RightArrow) && !alt) {
        if (d.dir && d.childCount && !u.open[s]) {
            u.open[s] = 1;
            u.rowsDirty = true;
        } else if (d.dir && d.childCount) {
            moveTo(idx + 1);
        }
        return true;
    }
    if (keyR(ImGuiKey_LeftArrow) && !alt) {
        if (d.dir && u.open[s] && s != 0) {
            u.open[s] = 0;
            u.rowsDirty = true;
        } else if (d.parent != kNoNode) {
            select(u, d.parent, true);
        }
        return true;
    }
    if ((key(ImGuiKey_Enter) || key(ImGuiKey_KeypadEnter)) && alt) {
        openProperties(a, {t.path(s)});
        return true;
    }
    if (key(ImGuiKey_Enter) || key(ImGuiKey_KeypadEnter)) {
        openNode(a, p, u, s);
        return true;
    }
    if (key(ImGuiKey_Delete)) {
        trashNode(a, u, s, shift);
        return true;
    }
    if (key(ImGuiKey_Menu) || (shift && key(ImGuiKey_F10))) {
        u.menuNode = s;
        u.openMenuReq = true;
        return true;
    }
    // Keys that act on the file list's selection do nothing here.
    if (ctrl && (key(ImGuiKey_A) || key(ImGuiKey_X) || key(ImGuiKey_V) || key(ImGuiKey_I) || key(ImGuiKey_C))) return true;
    if (key(ImGuiKey_F2)) return true;
    return false;
}

void drawUsage(App& a, Tab& t, int index, float x0, float y0, float x1, float y1) {
    Pane& p = t.panes[index];
    std::shared_ptr<UsageView> keep = p.usage;  // the header's Close button drops it mid-frame
    UsageView& u = *keep;
    const Palette& c = pal();
    bool activePane = !t.split || t.active == index;
    ImGui::PushID(index);
    ImGui::PushID("usage");
    drawHeader(a, p, u, x0, y0, x1);
    if (p.usage != keep) {  // closed or rescanned from the header
        ImGui::PopID();
        ImGui::PopID();
        return;
    }
    float by = y0 + headerH(a);
    if (!u.scan->done || !u.scan->error.empty()) {
        drawScanning(a, p, u, x0, by, x1, y1);
        ImGui::PopID();
        ImGui::PopID();
        return;
    }
    if (!u.prepared) prepare(u);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (narrow(a)) {
        int tab = u.tab;
        float sw = x1 - x0 - D(24);
        if (segmented("u_tabs", x0 + D(12), by + D(8), {"Folders", "Map", "Types"}, {Icon::AccountTree, Icon::Dashboard, Icon::Category}, tab,
                      sw / 3.0f / gS, 34))
            u.tab = tab;
        float cy = by + D(50);
        if (u.tab == 0) drawTree(a, p, u, x0, cy, x1, y1, activePane);
        else if (u.tab == 1) {
            float capH = D(56);
            drawMap(a, p, u, x0, cy - D(4), x1, y1 - capH);
            drawSelCaption(a, p, u, x0, y1 - capH, x1, y1);
        }
        else drawTypes(a, u, x0, cy, x1, y1);
    } else {
        float typesW = a.layout == Layout::Desktop ? D(300) : D(250);
        float avail = y1 - by;
        float topH = std::floor(avail * u.split);
        float midY = by + topH;
        drawTree(a, p, u, x0, by, x1 - typesW, midY, activePane);
        vline(dl, x1 - typesW, by, midY, c.borderSoft);
        drawTypes(a, u, x1 - typesW + D(1), by, x1, midY);
        // Splitter between the lists and the map (drag; double-click resets).
        hline(dl, x0, x1, midY, c.borderSoft);
        ImGui::SetCursorScreenPos(ImVec2(x0, midY - D(4)));
        ImGui::InvisibleButton("u_split", ImVec2(x1 - x0, D(8)));
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if (ImGui::IsItemActive()) u.split = std::clamp((ImGui::GetIO().MousePos.y - by) / avail, 0.22f, 0.8f);
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) u.split = 0.55f;
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) rect(dl, (x0 + x1) * 0.5f - D(18), midY - D(2), (x0 + x1) * 0.5f + D(18), midY + D(2), c.faint, 2);
        drawMap(a, p, u, x0, midY, x1, y1);
    }
    if (p.usage == keep) {
        if (u.openMenuReq) {
            u.openMenuReq = false;
            ImGui::OpenPopup("ctx_usage");
        }
        drawMenu(a, p, u);
    }
    ImGui::PopID();
    ImGui::PopID();
}

}  // namespace app
