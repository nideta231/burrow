// Right column: a large thumbnail or icon of the selection, its details and a text peek.
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <ctime>

#include "app/ui.h"
#include "fs/fmt.h"
#include "fs/mime.h"
#include "fs/thumbs.h"
#include "imgui_internal.h"
#include "ui/fileicons.h"
#include "ui/widgets.h"

namespace app {

using namespace ui;
namespace fsx = burrow::fs;

namespace {

struct TextPeek {
    std::string path;
    int64_t mtime = 0;
    std::vector<std::string> lines;
};

TextPeek& peekFor(const std::string& path, int64_t mtime) {
    static TextPeek cache;
    if (cache.path == path && cache.mtime == mtime) return cache;
    cache = TextPeek();
    cache.path = path;
    cache.mtime = mtime;
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return cache;
    char buf[6144];
    ssize_t n = read(fd, buf, sizeof buf);
    close(fd);
    if (n <= 0 || std::memchr(buf, 0, size_t(n))) return cache;
    std::string s(buf, size_t(n)), line;
    for (char ch : s) {
        if (ch == '\n') {
            cache.lines.push_back(line);
            line.clear();
            if (cache.lines.size() >= 60) break;
        } else if (ch == '\t') {
            line += "    ";
        } else if (ch != '\r') {
            line.push_back(ch);
        }
    }
    if (!line.empty() && cache.lines.size() < 60) cache.lines.push_back(line);
    return cache;
}

void kv(ImDrawList* dl, float x, float& y, float w, const char* k, const std::string& v) {
    if (v.empty()) return;
    const Palette& c = pal();
    text(dl, x, y, c.muted, k, Weight::Regular, sz::small);
    textFit(dl, x + D(84), y, w - D(84), c.text2, v, Weight::Regular, sz::small, true);
    y += D(22);
}

}  // namespace

void drawPreview(App& a, float x0, float y0, float x1, float y1) {
    const Palette& c = pal();
    Pane& p = a.pane();
    ImGui::SetCursorScreenPos(ImVec2(x0, y0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##preview", ImVec2(x1 - x0, y1 - y0), ImGuiChildFlags_None, ImGuiWindowFlags_NoNav);
    ImGui::PopStyleVar();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    rect(dl, x0, y0, x1, y1 + ImGui::GetScrollY(), c.surface);
    float pad = D(18);
    float w = x1 - x0 - pad * 2;
    float x = x0 + pad;
    float y = ImGui::GetCursorScreenPos().y + D(18);
    auto sel = selectedItems(p);
    if (sel.empty()) {
        // Nothing selected: describe the folder itself.
        Item self;
        self.dir = p.path != kTrashUri;
        self.name = p.search.active ? "Search results" : displayName(a, p.path);
        self.path = p.path;
        self.kind = fsx::FileKind::Folder;
        float big = std::min(w, D(150));
        drawFileIcon(dl, x0 + (x1 - x0) * 0.5f, y + big * 0.5f, big, fsx::FileKind::Folder, "",
                     IconStyle{false, false, false, p.search.active ? Icon::Search : placeGlyph(self.name, self.path)});
        y += big + D(16);
        float tw = textWidth(self.name, Weight::Semi, sz::title);
        textFit(dl, std::max(x, x0 + (x1 - x0 - tw) * 0.5f), y, w, c.text, self.name, Weight::Semi, sz::title, true);
        y += D(30);
        size_t folders = 0, files = 0;
        uint64_t bytes = 0;
        for (auto& it : p.items) {
            (it.dir ? folders : files)++;
            bytes += it.dir ? 0 : it.size;
        }
        if (p.search.active) {
            kv(dl, x, y, w, "Results", fsx::formatCount(p.search.total));
        } else {
            kv(dl, x, y, w, "Contains", fsx::plural(folders, "folder", "folders") + ", " + fsx::plural(files, "file", "files"));
            kv(dl, x, y, w, "Files size", fsx::formatBytes(bytes));
            if (p.space.total) kv(dl, x, y, w, "Free space", fsx::formatBytes(p.space.free) + " of " + fsx::formatBytes(p.space.total));
            kv(dl, x, y, w, "Location", fsx::tildePath(p.path, a.home));
        }
        y += D(12);
        textFit(dl, x, y, w, c.faint, "Select a file to see it here.", Weight::Regular, sz::small);
        ImGui::Dummy(ImVec2(1, y - ImGui::GetCursorScreenPos().y + D(30)));
        ImGui::EndChild();
        return;
    }
    if (sel.size() > 1) {
        uint64_t bytes = 0;
        size_t dirs = 0;
        for (auto* it : sel) {
            bytes += it->dir ? 0 : it->size;
            dirs += it->dir;
        }
        // A small stack of the first icons.
        float big = std::min(w, D(120));
        for (int k = std::min<int>(3, int(sel.size())) - 1; k >= 0; --k) {
            const Item* it = sel[size_t(k)];
            drawFileIcon(dl, x0 + (x1 - x0) * 0.5f + D(14) * (k - 1), y + big * 0.5f + D(6) * k, big * 0.8f, it->kind, it->ext);
        }
        y += big + D(26);
        std::string title = fsx::plural(sel.size(), "item selected", "items selected");
        float tw = textWidth(title, Weight::Semi, sz::title);
        text(dl, x0 + (x1 - x0 - tw) * 0.5f, y, c.text, title, Weight::Semi, sz::title);
        y += D(34);
        kv(dl, x, y, w, "Folders", std::to_string(dirs));
        kv(dl, x, y, w, "Files", std::to_string(sel.size() - dirs));
        kv(dl, x, y, w, "Size", fsx::formatBytes(bytes) + (dirs ? " + folders" : ""));
        y += D(10);
        if (button("pvprops", x, y, w, "Properties", ButtonKind::Secondary, Icon::Info)) openProperties(a, selection(p));
        ImGui::Dummy(ImVec2(1, y - ImGui::GetCursorScreenPos().y + D(60)));
        ImGui::EndChild();
        return;
    }
    const Item& it = *sel[0];
    float big = std::min(w, D(220));
    ImTextureID tex = 0;
    float aspect = 1;
    if (!it.dir && a.settings.thumbnails && !a.selftest && thumbnailable(it.name)) tex = a.thumbs.get(it.path, it.mtime, it.size, true, &aspect);
    float t = easeOutCubic(anim(ImHashStr(("pv" + it.path).c_str()), 1.0f, 10.0f, 0.0f));
    float iy = y + big * 0.5f + (1 - t) * D(8);
    if (tex) {
        float iw = big, ih = big / std::max(0.2f, aspect);
        if (ih > big) {
            ih = big;
            iw = big * aspect;
        }
        float cx = x0 + (x1 - x0) * 0.5f;
        shadow(dl, cx - iw * 0.5f, iy - ih * 0.5f, cx + iw * 0.5f, iy + ih * 0.5f, 8, 14, 0.35f * t);
        dl->AddImageRounded(ImTextureRef(tex), ImVec2(cx - iw * 0.5f, iy - ih * 0.5f), ImVec2(cx + iw * 0.5f, iy + ih * 0.5f),
                            ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, int(255 * t)), D(8));
    } else {
        drawFileIcon(dl, x0 + (x1 - x0) * 0.5f, iy, big * 0.8f, it.kind, it.ext,
                     IconStyle{it.hidden, it.link, false, it.dir ? placeGlyph(it.name, it.path) : Icon::None});
    }
    y += big + D(16);
    // Name, wrapped to two lines.
    std::string l1 = elide(it.name, w, Weight::Semi, sz::title, false);
    float tw = textWidth(l1, Weight::Semi, sz::title);
    text(dl, x0 + (x1 - x0 - tw) * 0.5f, y, c.text, l1, Weight::Semi, sz::title);
    y += D(24);
    std::string mime = fsx::mimeForPath(it.path, it.dir);
    std::string kindS = it.dir ? (it.children >= 0 ? fsx::plural(uint64_t(it.children), "item", "items") : "Folder")
                               : fsx::mimeDescription(mime) + "  ·  " + fsx::formatBytes(it.size);
    float kw = textWidth(kindS, Weight::Regular, sz::small);
    textFit(dl, std::max(x, x0 + (x1 - x0 - kw) * 0.5f), y, w, c.muted, kindS, Weight::Regular, sz::small);
    y += D(30);
    // Actions.
    float bw = (w - D(8)) * 0.5f;
    if (button("pvopen", x, y, bw, "Open", ButtonKind::Primary, it.dir ? Icon::FolderOpen : Icon::OpenInNew)) openItem(a, p, it);
    if (!it.dir) {
        if (button("pvwith", x + bw + D(8), y, bw, "Open with", ButtonKind::Secondary, Icon::OpenWith)) openWithDialog(a, {it.path});
    } else if (button("pvtab", x + bw + D(8), y, bw, "New tab", ButtonKind::Secondary, Icon::Tab)) {
        openItem(a, p, it, true);
    }
    y += D(50);
    hline(dl, x, x + w, y - D(8), c.borderSoft);
    y += D(4);
    int64_t now = std::time(nullptr);
    kv(dl, x, y, w, "Modified", a.selftest ? fsx::formatDateLong(it.mtime) : fsx::formatDate(it.mtime, now) + "  (" + fsx::formatDateLong(it.mtime).substr(0, 16) + ")");
    kv(dl, x, y, w, "Location", fsx::tildePath(it.folder.empty() ? fsx::parentPath(it.path) : it.folder, a.home));
    kv(dl, x, y, w, "Type", mime);
    if (it.mode) kv(dl, x, y, w, "Permissions", fsx::permissionString(it.mode));
    if (it.line) kv(dl, x, y, w, "Match", "line " + std::to_string(it.line));
    // Text peek for text and code.
    if (!it.dir && (it.kind == fsx::FileKind::Text || it.kind == fsx::FileKind::Code || mime.rfind("text/", 0) == 0) && it.size < (64 << 20)) {
        TextPeek& tp = peekFor(it.path, it.mtime);
        if (!tp.lines.empty()) {
            y += D(10);
            float bh = std::min(float(tp.lines.size()), 28.0f) * D(17) + D(20);
            rect(dl, x, y, x + w, y + bh, c.surface2, 8);
            ui::frame(dl, x, y, x + w, y + bh, c.borderSoft, 8);
            float ly = y + D(10);
            dl->PushClipRect(ImVec2(x + D(10), y), ImVec2(x + w - D(10), y + bh), true);
            for (size_t i = 0; i < tp.lines.size() && i < 28; ++i) {
                text(dl, x + D(10), ly, c.text2, tp.lines[i], Weight::Regular, sz::caption);
                ly += D(17);
            }
            dl->PopClipRect();
            y += bh + D(10);
        }
    }
    ImGui::Dummy(ImVec2(1, y - ImGui::GetCursorScreenPos().y + D(30)));
    ImGui::EndChild();
}

}  // namespace app
