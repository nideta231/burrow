// Drag and drop: the card at the pointer, dropping inside the window, files coming in from other apps
// and files going out to them (platform/dragout.h).
#include <SDL3/SDL.h>

#include <algorithm>
#include <cfloat>
#include <cmath>

#include "app/ui.h"
#include "fs/fmt.h"
#include "fs/mime.h"
#include "gfx/gl_api.h"
#include "gfx/gl_backend.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "platform/dragout.h"
#include "ui/fileicons.h"
#include "ui/theme.h"
#include "ui/widgets.h"

namespace app {

namespace fsx = burrow::fs;
using namespace ui;

namespace {

float cardWidth(const std::string& label) { return textWidth(label, Weight::Semi, sz::small) + D(48); }
float cardHeight() { return D(34); }

void drawCard(const App& a, ImDrawList* dl, float x, float y, const std::string& label, bool onTarget) {
    const Palette& c = pal();
    float w = cardWidth(label), h = cardHeight();
    rect(dl, x, y, x + w, y + h, c.raised, 9);
    ui::frame(dl, x, y, x + w, y + h, onTarget ? c.accent : c.border, 9);
    bool file = a.dragPaths.size() == 1 && !fsx::isDirectory(a.dragPaths[0]);
    drawFileIcon(dl, x + D(18), y + D(17), D(20), file ? fsx::kindFor(a.dragPaths[0], false) : fsx::FileKind::Folder,
                 a.dragPaths.size() == 1 ? fsx::extensionOf(a.dragPaths[0]) : "");
    textMid(dl, x + D(36), y, y + h, c.text, label, Weight::Semi, sz::small);
}

bool copyKey() { return ImGui::GetIO().KeyCtrl || (SDL_GetModState() & SDL_KMOD_CTRL); }
bool moveKey() { return ImGui::GetIO().KeyShift || (SDL_GetModState() & SDL_KMOD_SHIFT); }

void endDrag(App& a) {
    a.dragging.clear();
    a.dragPaths.clear();
    a.externalDrops.clear();
    a.dragExternal = a.dragOffered = a.dragSystem = a.dragForeign = a.dropHover = a.dropReady = false;
}

void drop(App& a) {
    if (a.dragExternal) {
        // Always a copy: SDL accepts drops from other apps as copies only.
        if (a.dropTarget.empty()) {
            toast(a, "Drop files on a folder to copy them there");
            return;
        }
        std::vector<std::string> paths;
        for (auto& p : a.externalDrops)
            if (fsx::parentPath(p) != a.dropTarget) paths.push_back(p);
        if (paths.empty()) toast(a, "Already in this folder");
        else dropOnto(a, paths, a.dropTarget, true);
    } else if (!a.dropTarget.empty() && a.dropTarget != a.dragging) {
        // Ctrl copies, Shift moves (also between drives), both together make links.
        if (copyKey() && moveKey() && a.dropTarget != kTrashUri) linkInto(a, a.dragPaths, a.dropTarget);
        else dropOnto(a, a.dragPaths, a.dropTarget, copyKey(), moveKey());
    }
}

// The card as pixels, for the display server to show outside our window.
dragout::Icon renderIcon(const App& a) {
    dragout::Icon ic;
    std::string label = a.dragPaths.size() == 1 ? fsx::baseName(a.dragPaths[0]) : fsx::plural(a.dragPaths.size(), "item", "items");
    if (label.size() > 40) {
        size_t cut = 38;
        while (cut > 0 && (label[cut] & 0xC0) == 0x80) --cut;  // not inside a UTF-8 character
        label = label.substr(0, cut) + "...";
    }
    ImGuiIO& io = ImGui::GetIO();
    ic.w = int(std::ceil(cardWidth(label)));
    ic.h = int(std::ceil(cardHeight()));
    ic.scale = std::max(1, int(std::ceil(io.DisplayFramebufferScale.x)));
    ic.offX = int(D(14));
    ic.offY = int(D(10));
    int w = ic.w * ic.scale, h = ic.h * ic.scale;

    ImDrawList dl(ImGui::GetDrawListSharedData());
    dl._ResetForNewFrame();
    dl.PushTexture(io.Fonts->TexRef);
    dl.PushClipRect(ImVec2(0, 0), ImVec2(float(ic.w), float(ic.h)));
    drawCard(a, &dl, 0, 0, label, false);
    ImDrawData dd;
    dd.Valid = true;
    dd.DisplaySize = ImVec2(float(ic.w), float(ic.h));
    dd.FramebufferScale = ImVec2(float(ic.scale), float(ic.scale));
    dd.Textures = &ImGui::GetPlatformIO().Textures;
    dd.AddDrawList(&dl);

    using burrow::gl;
    GLuint tex = 0, fbo = 0;
    gl.GenTextures(1, &tex);
    gl.BindTexture(GL_TEXTURE_2D, tex);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl.GenFramebuffers(1, &fbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER, fbo);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
        gl.Viewport(0, 0, w, h);
        gl.ClearColor(0, 0, 0, 0);
        gl.Clear(GL_COLOR_BUFFER_BIT);
        burrow::glBackendRender(&dd);
        std::vector<uint8_t> raw(size_t(w) * size_t(h) * 4);
        gl.PixelStorei(GL_PACK_ALIGNMENT, 1);
        gl.ReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, raw.data());
        ic.px.resize(size_t(w) * size_t(h));
        for (int y = 0; y < h; ++y)  // GL rows run bottom-up; blending on a clear target left premultiplied colours
            for (int x = 0; x < w; ++x) {
                const uint8_t* s = &raw[(size_t(h - 1 - y) * size_t(w) + size_t(x)) * 4];
                ic.px[size_t(y) * size_t(w) + size_t(x)] = uint32_t(s[3]) << 24 | uint32_t(s[0]) << 16 | uint32_t(s[1]) << 8 | s[2];
            }
    }
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    gl.DeleteFramebuffers(1, &fbo);
    gl.DeleteTextures(1, &tex);
    return ic;
}

}  // namespace

void drawDragGhost(App& a) {
    if (a.dragging.empty() || a.dragForeign) return;
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const Palette& c = pal();
    float x = io.MousePos.x + D(14), y = io.MousePos.y + D(10);
    bool copy = a.dragExternal || copyKey();
    std::string label;
    if (!a.dropTarget.empty()) label = std::string(!a.dragExternal && copyKey() && moveKey() ? "Link in" : copy ? "Copy to" : "Move to") + " " + displayName(a, a.dropTarget);
    if (a.dragExternal || a.dragSystem) {
        // The display server already shows what is being dragged: only add where it would go.
        if (label.empty() || !a.dropHover) return;
        y += cardHeight() + D(6);
        float w = textWidth(label, Weight::Semi, sz::small) + D(20);
        x = std::max(D(4), std::min(x, a.W - w - D(4)));
        y = std::min(y, a.H - D(30));
        rect(dl, x, y, x + w, y + D(26), c.raised, 8);
        ui::frame(dl, x, y, x + w, y + D(26), c.accent, 8);
        textMid(dl, x + D(10), y, y + D(26), c.text, label, Weight::Semi, sz::small);
        return;
    }
    if (label.empty()) label = fsx::plural(a.dragPaths.size(), "item", "items");
    shadow(dl, x, y, x + cardWidth(label), y + cardHeight(), 9, 12, 0.4f);
    drawCard(a, dl, x, y, label, !a.dropTarget.empty());
    if (a.dragPaths.size() > 1) badge(dl, x + D(4), y - D(10), std::to_string(a.dragPaths.size()), c.accent, c.onAccent);
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
}

void finishDrag(App& a) {
    if (a.dragging.empty()) return;
    ImGuiIO& io = ImGui::GetIO();
    if (a.dropReady) {
        // The drop point can reach ImGui a frame late (it spreads queued input over frames).
        if (std::fabs(io.MousePos.x - a.dropX) > 1.5f || std::fabs(io.MousePos.y - a.dropY) > 1.5f) {
            keepAnimating();
            return;
        }
        drop(a);
        endDrag(a);
        return;
    }
    if (a.dragExternal) return;  // ends with a drop or leave event
    if (a.dragSystem) {
        // Dropped elsewhere or cancelled. Over our own window SDL's drop event is still on its way.
        if (!dragout::active() && !a.dropHover) endDrag(a);
        return;
    }
    if (ImGui::IsMouseDown(0)) {
        if (a.dragForeign) keepAnimating();
        return;
    }
    if (a.dragForeign) {
        dragout::release();
    } else {
        dragout::cancel();
        drop(a);
    }
    endDrag(a);
}

void cancelDrag(App& a) {
    dragout::cancel();
    endDrag(a);
    ImGui::ClearActiveID();  // or the held row would start the drag again
}

void dragEvent(App& a, const SDL_Event& e) {
    if (e.type == SDL_EVENT_DROP_POSITION) {
        if (a.dropReady) return;
        if (a.dragging.empty()) {
            a.dragging = "external:";
            a.dragExternal = true;
        }
        a.dropHover = true;
        a.dropX = e.drop.x;
        a.dropY = e.drop.y;
    } else if (e.type == SDL_EVENT_DROP_FILE && e.drop.data) {
        a.externalDrops.push_back(e.drop.data);
    } else if (e.type == SDL_EVENT_DROP_COMPLETE) {  // also sent when the drag leaves the window
        if (a.dropHover && !a.externalDrops.empty()) {
            a.dropReady = true;
            return;
        }
        a.dropHover = false;
        a.externalDrops.clear();
        if (a.dragExternal) endDrag(a);
        ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    }
}

void dragBeforeFrame(App& a) {
    ImGuiIO& io = ImGui::GetIO();
    if (a.dropHover) {
        io.AddMousePosEvent(a.dropX, a.dropY);
    } else if (a.dragOffered && !a.dragSystem) {
        a.dragForeign = dragout::track();
        if (a.dragForeign) io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);  // nothing in here is under the pointer
    }
}

void dragAfterFrame(App& a) {
    if (a.dragging.empty() || a.dragExternal || a.dragOffered || a.dragging == kTrashUri) return;
    if (dragout::backend() == dragout::Backend::Off) return;
    a.dragOffered = true;
    if (dragout::begin(a.dragPaths, renderIcon(a))) a.dragSystem = dragout::backend() == dragout::Backend::Wayland;
    else a.dragOffered = false;
}

}  // namespace app
