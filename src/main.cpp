// Burrow: a fast, light file manager with instant search, built on SDL3 + Dear ImGui.
// `burrow <command>` runs the CLI (search, status, daemon, bench); no command opens the window.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "app/columns.h"
#include "app/ui.h"
#include "cli.h"
#include "core/loop.h"
#include "fs/fmt.h"
#include "gfx/gl_api.h"
#include "gfx/gl_backend.h"
#include "gfx/renderer.h"
#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_internal.h"
#include "platform/dragout.h"
#include "ui/theme.h"
#include <malloc.h>

using namespace burrow;

namespace app {
int runSelftest(const char* outDir);  // selftest.cpp
}

namespace {

Uint32 gWakeEvent = 0;

struct Boot {
    SDL_Window* window = nullptr;
    SDL_GLContext gl = nullptr;
    GlBackendKind backend = GlBackendKind::OpenGLES;
    const char* glsl = "#version 300 es";
};

bool createWindow(int w, int h, const RendererCandidate& cand, bool hidden, Boot& out, std::string& err) {
    SDL_GL_ResetAttributes();
    GlBackendKind backend = GlBackendKind::OpenGLES;
    const char* glsl = "#version 300 es";
    if (cand.kind == RendererKind::OpenGL) {
        backend = GlBackendKind::OpenGL;
        glsl = "#version 330 core";
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    } else {
        if (cand.kind == RendererKind::Software) SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    }
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (hidden) flags |= SDL_WINDOW_HIDDEN;
    SDL_Window* win = SDL_CreateWindow("Burrow", w, h, flags);
    if (!win) {
        err = SDL_GetError();
        return false;
    }
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!ctx || !SDL_GL_MakeCurrent(win, ctx) || !gl.load()) {
        err = ctx ? "OpenGL entry points missing" : SDL_GetError();
        if (ctx) SDL_GL_DestroyContext(ctx);
        SDL_DestroyWindow(win);
        return false;
    }
    out.window = win;
    out.gl = ctx;
    out.backend = backend;
    out.glsl = glsl;
    return true;
}

void applyScale(float density, float textScale) {
    ui::gS = std::max(0.5f, density * textScale);
    ImGuiStyle& st = ImGui::GetStyle();
    st.FontSizeBase = ui::D(ui::sz::body);
    st.FontScaleDpi = 1.0f;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1) {
        int rc = runCli(argc, argv);
        if (rc >= 0) return rc;
    }
    SDL_SetHint(SDL_HINT_APP_NAME, "Burrow");
    SDL_SetHint(SDL_HINT_APP_ID, "io.github.nideta231.Burrow");
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    const char* forced = SDL_getenv("BURROW_FORCE_RENDERER");
    if (forced && !std::strcmp(forced, "software")) setenv("LIBGL_ALWAYS_SOFTWARE", "1", 1);
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        std::fprintf(stderr, "burrow: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    const char* selftestDir = SDL_getenv("BURROW_SELFTEST");
    int w = 1280, h = 800;
    if (const char* s = SDL_getenv("BURROW_SIZE")) std::sscanf(s, "%dx%d", &w, &h);
    if (selftestDir) w = h = 64;
    Boot boot;
    std::string lastErr;
    for (const RendererCandidate& c : rendererCandidates(forced)) {
        std::string err;
        if (createWindow(w, h, c, selftestDir != nullptr, boot, err)) break;
        lastErr = std::string(c.name) + ": " + err;
    }
    if (!boot.window) {
        std::fprintf(stderr, "burrow: no usable OpenGL/GLES renderer (%s)\n", lastErr.c_str());
        SDL_Quit();
        return 1;
    }
    SDL_GL_SetSwapInterval(1);
    if (SDL_getenv("BURROW_MEMLOG")) std::fprintf(stderr, "mem after GL: %zu KB\n", mallinfo2().uordblks / 1024);
    SDL_SetWindowMinimumSize(boot.window, 360, 480);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigInputTextCursorBlink = true;
    // Ctrl+Tab switches Burrow's tabs: turn off ImGui's own window switcher on the same keys.
    ImGui::GetCurrentContext()->ConfigNavWindowingKeyNext = 0;
    ImGui::GetCurrentContext()->ConfigNavWindowingKeyPrev = 0;
    ui::initFonts();
    ImGui_ImplSDL3_InitForOpenGL(boot.window, boot.gl);
    if (!glBackendInit(boot.backend, boot.glsl)) {
        std::fprintf(stderr, "burrow: ImGui renderer init failed\n");
        return 1;
    }
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowBorderSize = 0;
    style.ScrollbarRounding = 6;
    style.FrameRounding = 6;

    if (selftestDir) {
        int rc = app::runSelftest(selftestDir);
        glBackendShutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        SDL_GL_DestroyContext(boot.gl);
        SDL_DestroyWindow(boot.window);
        SDL_Quit();
        return rc;
    }

    gWakeEvent = SDL_RegisterEvents(2);  // +0 wake, +1 folder changed (state.cpp pushes SDL_EVENT_USER + 1)
    app::App a;
    a.wake = [] {
        SDL_Event e{};
        e.type = gWakeEvent;
        SDL_PushEvent(&e);
    };
    if (const char* t = SDL_getenv("BURROW_TOUCH")) a.touch = std::atoi(t) != 0;
    std::vector<std::string> open;
    for (int i = 1; i < argc; ++i)
        if (argv[i][0] != '-') open.push_back(argv[i]);
    if (SDL_getenv("BURROW_MEMLOG")) std::fprintf(stderr, "mem before init: %zu KB\n", mallinfo2().uordblks / 1024);
    app::init(a, open);
    dragout::init(boot.window);
    if (SDL_getenv("BURROW_MEMLOG")) std::fprintf(stderr, "mem after init: %zu KB\n", mallinfo2().uordblks / 1024);
    ui::setTheme(a.settings.theme, a.settings.accent);
    float density = SDL_GetWindowDisplayScale(boot.window);
    if (density <= 0.01f) density = 1.0f;
    if (const char* s = SDL_getenv("BURROW_SCALE")) density = float(std::atof(s));
    std::string lastTheme = a.settings.theme + a.settings.accent;

    bool quit = false, redraw = true;
    int settle = 3;
    while (!quit) {
        if (redraw) {
            applyScale(density, a.settings.textScale);
            if (a.settings.theme == "system") {
                static bool lastDark = ui::systemPrefersDark();
                if (ui::systemPrefersDark() != lastDark) {
                    lastDark = !lastDark;
                    ui::setTheme(a.settings.theme, a.settings.accent);
                }
            }
            app::frame(a);
            ui::animFrame(a.now);
            glBackendNewFrame();
            ImGui_ImplSDL3_NewFrame();
            app::dragBeforeFrame(a);
            ImGui::NewFrame();
            app::handleShortcuts(a);
            app::drawApp(a);
            ImGui::Render();
            int fbW = 0, fbH = 0;
            SDL_GetWindowSizeInPixels(boot.window, &fbW, &fbH);
            gl.Viewport(0, 0, fbW, fbH);
            ImVec4 bg = ImGui::ColorConvertU32ToFloat4(ui::pal().bg);
            gl.ClearColor(bg.x, bg.y, bg.z, 1.0f);
            gl.Clear(GL_COLOR_BUFFER_BIT);
            glBackendRender(ImGui::GetDrawData());
            SDL_GL_SwapWindow(boot.window);
            app::dragAfterFrame(a);
            a.thumbs.trim();
            if (const char* sf = SDL_getenv("BURROW_UI_STATE")) {
                // Test hook (tests/e2e): what the window shows, so a failing step can say why.
                // Written to a temp file and renamed, so a reader never sees a half-written state.
                std::string tmp = std::string(sf) + ".tmp";
                if (FILE* f = std::fopen(tmp.c_str(), "w")) {
                    app::Pane& p = a.pane();
                    std::fprintf(f, "path=%s\nsearch=%d text=%s results=%zu\nselected=", p.path.c_str(), int(p.search.active),
                                 p.search.text.c_str(), p.items.size());
                    for (auto& x : p.selected) std::fprintf(f, "%s;", x.c_str());
                    std::fprintf(f, "\nclipboard=%zu cut=%d jobs=%d undo=%zu namedlg=%d\ntoasts=", a.clipboard.size(),
                                 int(a.clipboardCut), int(a.jobs.anyActive()), a.undo.size(), int(a.dlg.nameOpen));
                    for (auto& t : a.toasts) std::fprintf(f, "%s | ", t.text.c_str());
                    std::fprintf(f, "\ndrag=%s external=%d system=%d foreign=%d hover=%d target=%s\n", a.dragging.c_str(), int(a.dragExternal),
                                 int(a.dragSystem), int(a.dragForeign), int(a.dropHover), a.dropTarget.c_str());
                    std::fprintf(f, "tabs=%zu tab=%d redo=%zu split=%d active=%d menu=%d typing=%d pathedit=%d dialog=%s help=%d settings=%d place=%d filter=%d zoom=%d thumbs=%d hidden=%d side=%d preview=%d view=%s\nother=%s\nfocus=%s\n", a.tabs.size(), a.activeTab,
                                 a.redo.size(), int(a.tab().split), a.tab().active,
                                 int(ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)), int(ImGui::GetIO().WantTextInput), int(a.pathEditing),
                                 a.dlg.propsOpen ? "props" : a.dlg.nameOpen ? a.dlg.nameKind.c_str() : a.dlg.deleteOpen ? "delete" : "-",
                                 int(a.dlg.helpOpen), int(a.dlg.settingsOpen), a.placeCursor, int(p.filterOpen), int(a.settings.zoom * 10 + 0.5f),
                                 int(a.settings.thumbnails), int(a.settings.showHidden), int(a.settings.showSidebar), int(a.settings.showPreview),
                                 a.settings.view.c_str(), a.tab().panes[a.tab().split ? 1 - a.tab().active : 1].path.c_str(), p.focus.c_str());
                    std::fprintf(f, "sort=%s %d searchsort=%s %d first=%s\n", a.settings.sort.c_str(), int(a.settings.sortDesc), p.search.sort.c_str(),
                                 int(p.search.sortDesc), p.items.empty() ? "" : p.items[0].name.c_str());
                    std::fprintf(f, "columns=%s|%s|%s\n", a.settings.columns.c_str(), a.settings.columnsSearch.c_str(), a.settings.columnsTrash.c_str());
                    std::fprintf(f, "header=%.0f", p.headerY);
                    for (auto& b : p.headerBoxes) std::fprintf(f, " %s:%.0f:%.0f", app::colDef(app::Col(int(b[0]))).id, b[1], b[2]);
                    std::fprintf(f, "\n");
                    if (p.usage) {
                        const app::UsageView& u = *p.usage;
                        bool done = u.scan && u.scan->done && u.scan->error.empty();
                        const auto& t = u.scan->tree;
                        auto at = [&](uint32_t n) { return done && n < t.nodes.size() ? t.path(n) : std::string(); };
                        std::fprintf(f, "usage=%s done=%d size=%llu sel=%s zoom=%s type=%s menu=%d stale=%d\n", u.root.c_str(), int(done),
                                     done ? (unsigned long long)t.nodes[0].size : 0ull, at(u.sel).c_str(), at(u.zoom).c_str(),
                                     done && u.type >= 0 ? t.exts[size_t(u.type)].ext.c_str() : "",
                                     int(ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)), int(u.stale));
                    }
                    std::fclose(f);
                    std::rename(tmp.c_str(), sf);
                }
            }
            if (SDL_getenv("BURROW_MEMLOG") && ImGui::GetFrameCount() % 60 == 3) std::fprintf(stderr, "mem frame %d: %zu KB\n", ImGui::GetFrameCount(), mallinfo2().uordblks / 1024);
            redraw = false;
            if (a.quit) break;
        }
        // Sleep until input, a worker wake-up, or the next deadline; draw continuously only while animating.
        double nowMs = double(SDL_GetTicks());
        int timeout = nextLoopTimeoutMs(nowMs, nowMs + (app::nextWake(a) - a.now) * 1000.0);
        bool queued = GImGui && GImGui->InputEventsQueue.Size > 0;
        if (ui::animating() || settle > 0 || queued) {
            timeout = 0;
            if (settle > 0) --settle;
        }
        SDL_Event e;
        bool got = timeout == 0 ? SDL_PollEvent(&e) : SDL_WaitEventTimeout(&e, timeout);
        dragout::pump();
        if (!got) {
            redraw = true;
            continue;
        }
        while (got) {
            if (e.type == gWakeEvent) {
                // worker finished something
            } else if (e.type == gWakeEvent + 1) {
                auto* s = static_cast<std::string*>(e.user.data1);
                if (s) {
                    size_t pos = 0;
                    while (pos < s->size()) {
                        size_t comma = s->find(',', pos);
                        int wd = std::atoi(s->c_str() + pos);
                        auto it = a.watchByWd.find(wd);
                        if (it != a.watchByWd.end())
                            for (auto& t : a.tabs)
                                for (auto& p : t.panes)
                                    if (p.path == it->second) p.needsReload = true;
                        if (comma == std::string::npos) break;
                        pos = comma + 1;
                    }
                    delete s;
                }
            } else {
                ImGui_ImplSDL3_ProcessEvent(&e);
            }
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) quit = true;
            app::dragEvent(a, e);
            if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_X1) app::goBack(a, a.pane());
            if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_X2) app::goForward(a, a.pane());
            if (e.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
                float d = SDL_GetWindowDisplayScale(boot.window);
                if (d > 0.01f && !SDL_getenv("BURROW_SCALE")) density = d;
            }
            if (e.type == SDL_EVENT_SYSTEM_THEME_CHANGED) ui::setTheme(a.settings.theme, a.settings.accent);
            redraw = true;
            settle = std::max(settle, 2);
            got = SDL_PollEvent(&e);
        }
        if (a.settings.theme + a.settings.accent != lastTheme) {
            lastTheme = a.settings.theme + a.settings.accent;
            ui::setTheme(a.settings.theme, a.settings.accent);
        }
    }
    dragout::shutdown();
    app::shutdown(a);
    glBackendShutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DestroyContext(boot.gl);
    SDL_DestroyWindow(boot.window);
    SDL_Quit();
    return 0;
}
