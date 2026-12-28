// BURROW_SELFTEST=<dir>: renders every main screen off-screen at desktop, tablet and phone sizes
// in both themes, from a generated demo home folder, and writes PNGs (used for the README and
// for layout checks in CI). Search results are injected (no daemon needed).
#include <SDL3/SDL.h>
#include <algorithm>
#include <cctype>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include "app/ui.h"
#include "core/png.h"
#include "fs/fmt.h"
#include "fs/mime.h"
#include "gfx/gl_api.h"
#include "gfx/gl_backend.h"
#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_internal.h"
#include "ui/theme.h"
#include "ui/widgets.h"

namespace app {

namespace fsx = burrow::fs;

namespace {

const int64_t kNow = 1797994800;  // Wed 23 Dec 2026 10:00 (UTC+7)

void mkfile(const std::string& path, size_t bytes, int64_t ageSec) {
    std::string dir = fsx::parentPath(path);
    std::string cur;
    for (auto& part : fsx::pathParts(dir)) {
        cur = part == "/" ? "/" : fsx::joinPath(cur, part);
        mkdir(cur.c_str(), 0755);
    }
    if (path.back() == '/') return;
    std::ofstream o(path, std::ios::binary);
    std::string chunk(std::min<size_t>(bytes, 65536), 'x');
    if (fsx::extensionOf(path) == "md" || fsx::extensionOf(path) == "txt" || fsx::extensionOf(path) == "cpp")
        chunk = "# Notes\n\nBurrow keeps one small index of every file name and searches it as you type.\n";
    size_t left = bytes;
    while (left > 0) {
        size_t n = std::min(left, chunk.size());
        o.write(chunk.data(), long(n));
        left -= n;
    }
    o.close();
    struct timeval tv[2];
    tv[0].tv_sec = tv[1].tv_sec = kNow - ageSec;
    tv[0].tv_usec = tv[1].tv_usec = 0;
    utimes(path.c_str(), tv);
}

void mkdirAged(const std::string& path, int64_t ageSec) {
    mkfile(path + "/", 0, 0);
    struct timeval tv[2];
    tv[0].tv_sec = tv[1].tv_sec = kNow - ageSec;
    tv[0].tv_usec = tv[1].tv_usec = 0;
    utimes(path.c_str(), tv);
}

std::string makeDemoHome(const std::string& root) {
    std::string h = root + "/home/sam";
    const int64_t D = 86400;
    struct F {
        const char* p;
        size_t sz;
        int64_t age;
    } files[] = {
        {"Documents/Invoices/invoice-2026-11.pdf", 182000, 30 * D}, {"Documents/Invoices/invoice-2026-12.pdf", 176000, 2 * D},
        {"Documents/Invoices/invoice-2026-10.pdf", 169000, 61 * D}, {"Documents/Invoices/invoice-2026-09.pdf", 174000, 92 * D},
        {"Documents/Invoices/Invoice template.odt", 31000, 300 * D}, {"Downloads/invoice-acme-hosting.pdf", 88000, 6 * D},
        {"Workspace/website/invoices.html", 5200, 25 * D},
        {"Documents/Taxes 2025.xlsx", 48000, 90 * D}, {"Documents/Lease agreement.docx", 92000, 200 * D},
        {"Documents/notes.md", 2400, 3600}, {"Downloads/burrow-0.1.0-x86_64.AppImage", 3900000, 7200},
        {"Downloads/holiday-photos.zip", 412000000, 5 * D}, {"Downloads/manual.pdf", 2300000, 12 * D},
        {"Pictures/Screenshots/screen-01.png", 820000, 1 * D}, {"Pictures/Trip/beach.jpg", 3400000, 40 * D},
        {"Music/Lofi/rain.flac", 31000000, 60 * D}, {"Videos/demo.mp4", 88000000, 9 * D},
        {"Workspace/burrow/src/main.cpp", 9900, 1800}, {"Workspace/burrow/README.md", 12000, 1800},
        {"Workspace/website/index.html", 7000, 20 * D}, {"Desktop/todo.txt", 300, 4 * 3600},
        {"report-q4.pdf", 640000, 3 * D}, {"budget.ods", 22000, 6 * D}, {"presentation.pptx", 5400000, 10 * D},
        {"photo-0412.jpg", 2900000, 14 * D}, {"backup.tar.zst", 920000000, 33 * D}, {"song.mp3", 6100000, 50 * D},
        {"run.sh", 400, 70 * D}, {".bashrc", 3700, 100 * D},
    };
    for (auto& f : files) mkfile(h + "/" + f.p, f.sz, f.age);
    for (const char* d : {"Documents/Invoices", "Desktop", "Documents", "Downloads", "Music", "Pictures", "Videos", "Workspace", "Games"})
        mkdirAged(h + "/" + d, 2 * D);
    std::ofstream ud(h + "/.config/user-dirs.dirs");
    mkfile(h + "/.config/burrow/x", 0, 0);
    unlink((h + "/.config/burrow/x").c_str());
    return h;
}

struct Step {
    const char* name;
    std::function<void(App&)> setup;
};

void waitLoads(App& a) {
    for (int i = 0; i < 200; ++i) {
        frame(a);
        bool busy = false;
        for (auto& t : a.tabs)
            for (auto& p : t.panes) busy |= p.loading;
        if (!busy) return;
        SDL_Delay(5);
    }
}

void fakeSearch(App& a, const std::string& text, const std::vector<std::string>& paths, double ms) {
    Pane& p = a.pane();
    startSearch(a, p);
    p.search.text = text;
    p.search.dirty = false;
    p.search.total = paths.size();
    p.search.ms = ms;
    p.search.words = {text};
    p.items.clear();
    for (auto& path : paths) {
        fsx::FileEntry e;
        if (!fsx::statEntry(path, e)) continue;
        Item it;
        it.name = e.name;
        it.path = path;
        it.folder = fsx::parentPath(path);
        it.size = e.size;
        it.mtime = e.mtime;
        it.dir = e.dir;
        it.kind = fsx::kindFor(e.name, e.dir);
        it.ext = e.dir ? "" : fsx::extensionOf(e.name);
        p.items.push_back(it);
    }
}

// Guard for the squashed "Sort by" row: every menu row (plain or submenu) must be one full row
// tall, be hit-testable over that whole height, and never overlap the next row in its menu.
bool checkMenuRows(const std::vector<ui::MenuRowLog>& rows, const std::string& name) {
    bool ok = !rows.empty(), sawSub = false, sawSubOpen = false;
    float rh = ui::menuRowH();
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        if (r.label == "Sort by") sawSub = true;
        if (r.label == "Name") sawSubOpen = true;
        bool bad = std::fabs((r.y1 - r.y0) - rh) > 0.5f || r.hit0 > r.y0 + 1.0f || r.hit1 < r.y1 - 1.0f || r.next < r.y1 - 0.5f;
        for (size_t j = i + 1; j < rows.size(); ++j)
            if (rows[j].window == r.window) {
                if (rows[j].y0 < r.y1 - 0.5f) bad = true;
                break;
            }
        if (bad) {
            std::printf("SELFTEST menu row \"%s\" in %s: drawn %.1f-%.1f hit %.1f-%.1f next %.1f\n", r.label.c_str(), name.c_str(),
                        r.y0, r.y1, r.hit0, r.hit1, r.next);
            ok = false;
        }
    }
    if (!sawSub || !sawSubOpen) {
        std::printf("SELFTEST %s: Sort by submenu not shown (rows=%zu)\n", name.c_str(), rows.size());
        ok = false;
    }
    return ok;
}

// Guard for settings rows: a description never runs under its control (the "Text size" hint used to sit
// under the Small/Default/Large buttons on phones), and rows never overlap the next one.
bool checkSettingsRows(const std::vector<SettingsRowLog>& rows, const std::string& name) {
    bool ok = !rows.empty();
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        bool sideBySide = r.ctrlY0 < r.textBottom - 0.5f && r.ctrlY1 > r.rowTop + 0.5f;
        bool bad = (sideBySide && r.textRight > r.ctrlX0 - 2.0f) || r.rowBottom < r.textBottom - 0.5f ||
                   r.rowBottom < r.ctrlY1 - 0.5f || (i + 1 < rows.size() && rows[i + 1].rowTop < r.rowBottom - 0.5f) ||
                   // an empty band between rows (the accent swatches once left a ~50 px hole on phones)
                   (i + 1 < rows.size() && rows[i + 1].rowTop > r.rowBottom + ui::D(16));
        if (bad) {
            std::printf("SELFTEST settings row \"%s\" in %s: text right %.1f bottom %.1f, control %.1f,%.1f-%.1f,%.1f, row %.1f-%.1f\n",
                        r.title.c_str(), name.c_str(), r.textRight, r.textBottom, r.ctrlX0, r.ctrlY0, r.ctrlX1, r.ctrlY1, r.rowTop,
                        r.rowBottom);
            ok = false;
        }
    }
    if (rows.empty()) std::printf("SELFTEST %s: no settings rows logged\n", name.c_str());
    return ok;
}

}  // namespace

int runSelftest(const char* outDir) {
    mkdir(outDir, 0755);
    // Absolute: paths in the app (and the disk usage tree) are absolute; a relative "shots" broke lookups.
    std::string root = std::string(outDir) + "/demo-root";
    if (root[0] != '/') {
        char cwd[4096];
        if (getcwd(cwd, sizeof cwd)) root = std::string(cwd) + "/" + root;
    }
    std::string home = makeDemoHome(root);
    setenv("HOME", home.c_str(), 1);
    setenv("XDG_CONFIG_HOME", (home + "/.config").c_str(), 1);
    setenv("XDG_DATA_HOME", (home + "/.local/share").c_str(), 1);
    setenv("XDG_CACHE_HOME", (home + "/.cache").c_str(), 1);
    std::vector<Step> steps = {
        {"home", [&](App& a) { selectOnly(a.pane(), home + "/report-q4.pdf"); }},
        {"grid", [&](App& a) {
             a.settings.view = "grid";
             navigate(a, a.pane(), home + "/Downloads");
             waitLoads(a);
             selectOnly(a.pane(), home + "/Downloads/holiday-photos.zip");
         }},
        {"search", [&](App& a) {
             // Every name in the demo home that really contains the word, newest first.
             std::vector<std::pair<int64_t, std::string>> found;
             std::function<void(const std::string&)> walk = [&](const std::string& dir) {
                 fsx::Listing l;
                 if (!fsx::listDir(dir, l)) return;
                 for (auto& e : l.entries) {
                     if (e.hidden || e.link) continue;
                     std::string lower = e.name;
                     for (char& c : lower) c = char(std::tolower((unsigned char)c));
                     std::string path = dir + "/" + e.name;
                     if (lower.find("invoice") != std::string::npos) found.emplace_back(e.mtime, path);
                     if (e.dir) walk(path);
                 }
             };
             walk(home);
             std::sort(found.rbegin(), found.rend());
             std::vector<std::string> paths;
             for (auto& f : found) paths.push_back(f.second);
             fakeSearch(a, "invoice", paths, 3.2);
         }},
        {"menu", [&](App& a) {
             selectOnly(a.pane(), home + "/presentation.pptx");
             a.menuTarget = home + "/presentation.pptx";
         }},
        {"split", [&](App& a) {
             toggleSplit(a);
             navigate(a, a.tab().panes[1], home + "/Documents");
             waitLoads(a);
         }},
        {"settings", [&](App& a) {
             a.dlg.settingsOpen = true;
             a.dlg.settingsTab = 2;
         }},
        {"settings-look", [&](App& a) {
             a.dlg.settingsOpen = true;
             a.dlg.settingsTab = 0;
         }},
        {"settings-behaviour", [&](App& a) {
             a.dlg.settingsOpen = true;
             a.dlg.settingsTab = 1;
         }},
        {"mainmenu", [&](App& a) { a.mainMenuReq = true; }},
        {"longpress", [&](App&) {}},
        {"usage", [&](App& a) {
             openUsage(a, a.pane(), home);
             waitLoads(a);
         }},
        {"usagetype", [&](App& a) {
             openUsage(a, a.pane(), home);
             waitLoads(a);
             if (!a.pane().usage) return;  // the shot then fails the "drawn" check instead of crashing
             UsageView& u = *a.pane().usage;
             const auto& t = u.scan->tree;
             // Downloads open in the tree, the zip selected, zip type highlighted in the map.
             uint32_t dl = t.find(home + "/Downloads"), zip = t.find(home + "/Downloads/holiday-photos.zip");
             u.open.assign(t.nodes.size(), 0);
             u.open[0] = 1;
             if (dl != burrow::fs::kNoNode) u.open[dl] = 1;
             u.sel = zip;
             for (size_t i = 0; i < t.exts.size(); ++i)
                 if (t.exts[i].ext == "zip") u.type = int(i);
             u.rowsDirty = u.mapDirty = true;
             u.tab = 1;
         }},
        {"columns", [&](App& a) {  // rearranged, with extra columns and a big zoom
             a.settings.columns = "permissions:96,name:0,ext:80,size:82,kind:110";
             a.settings.sort = "size";
             a.settings.sortDesc = true;
             a.settings.zoom = 1.9f;
             a.settings.textScale = 1.15f;
             applyView(a);
             waitLoads(a);
         }},
        {"shortcuts", [&](App& a) { a.dlg.helpOpen = true; }},
        {"rename", [&](App& a) {
             selectOnly(a.pane(), home + "/photo-0412.jpg");
             startRename(a, a.pane());
         }},
    };
    struct Size {
        const char* tag;
        int w, h;
        float scale;
    };
    std::vector<Size> sizes = {{"desktop", 1440, 900, 1.0f}, {"tablet", 900, 1200, 1.0f}, {"phone", 412, 892, 1.0f}};
    // BURROW_SELFTEST_SIZES=1280x800,1920x1080,900x700: other window sizes (tagged "<w>x<h>") for audits.
    static std::vector<std::string> sizeTags;
    if (const char* list = SDL_getenv("BURROW_SELFTEST_SIZES")) {
        sizes.clear();
        sizeTags.clear();
        std::string s = list;
        for (size_t at = 0; at < s.size();) {
            size_t end = s.find(',', at);
            if (end == std::string::npos) end = s.size();
            int w = 0, h = 0;
            if (std::sscanf(s.substr(at, end - at).c_str(), "%dx%d", &w, &h) == 2 && w > 0 && h > 0)
                sizeTags.push_back(std::to_string(w) + "x" + std::to_string(h));
            at = end + 1;
        }
        for (auto& t : sizeTags) {
            int w = 0, h = 0;
            std::sscanf(t.c_str(), "%dx%d", &w, &h);
            sizes.push_back({t.c_str(), w, h, 1.0f});
        }
    }
    const char* only = SDL_getenv("BURROW_SELFTEST_ONLY");
    int failures = 0, shots = 0;
    for (const char* theme : {"dark", "light"}) {
        for (auto& sz : sizes) {
            int fbW = int(sz.w * sz.scale), fbH = int(sz.h * sz.scale);
            GLuint fbo = 0, tex = 0;
            burrow::gl.GenTextures(1, &tex);
            burrow::gl.BindTexture(GL_TEXTURE_2D, tex);
            burrow::gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, fbW, fbH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            burrow::gl.GenFramebuffers(1, &fbo);
            burrow::gl.BindFramebuffer(GL_FRAMEBUFFER, fbo);
            burrow::gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
            for (auto& st : steps) {
                std::string name = std::string(st.name) + "-" + sz.tag + "-" + theme;
                if (only && !std::strstr(name.c_str(), only)) continue;
                ImGuiContext& g = *ImGui::GetCurrentContext();
                while (!g.OpenPopupStack.empty()) ImGui::ClosePopupToLevel(g.OpenPopupStack.Size - 1, true);
                ImGui::ClearActiveID();
                ImGui::FocusWindow(nullptr);
                App a;
                a.selftest = true;
                init(a, {home});
                a.settings = Settings();
                a.settings.theme = theme;
                a.settings.showPreview = true;
                waitLoads(a);
                ui::setTheme(theme, "amber");
                // Same sidebar on every machine: demo drives instead of the host's.
                a.drives.clear();
                fsx::Place d1{fsx::PlaceKind::Drive, "System", "/", "/dev/nvme0n1p2", "btrfs", 512ull << 30, 191ull << 30, true, false, true};
                fsx::Place d2{fsx::PlaceKind::Drive, "Games", root + "/mnt/games", "/dev/sda1", "ext4", 2000ull << 30, 410ull << 30, true, false, false};
                fsx::Place d3{fsx::PlaceKind::Removable, "USB stick", root + "/media/usb", "/dev/sdb1", "exfat", 64ull << 30, 51ull << 30, true, true, false};
                a.drives = {d1, d2, d3};
                a.trashCount = 3;
                bool menuStep = std::strcmp(st.name, "menu") == 0;
                bool mainMenuStep = std::strcmp(st.name, "mainmenu") == 0;
                bool longStep = std::strcmp(st.name, "longpress") == 0;
                bool settingsStep = std::strncmp(st.name, "settings", 8) == 0;
                std::vector<SettingsRowLog> setRows;
                // Phones run in touch mode (a tap opens, so the long press must not); wider windows only see
                // the touchscreen as the pointer source.
                std::vector<ui::MenuRowLog> rows;
                bool phoneSize = sz.w < 600;
                if (longStep && phoneSize) a.touch = true;
                ImVec2 mouse = menuStep ? (phoneSize ? ImVec2(200, 547) : ImVec2(float(fbW) * 0.32f, 430)) : ImVec2(-1e5f, -1e5f);
                ui::gS = sz.scale;
                ImGui::GetStyle().FontSizeBase = ui::D(ui::sz::body);
                st.setup(a);
                waitLoads(a);
                for (int k = 0; k < 40; ++k) {  // let animations settle
                    frame(a);
                    ui::animFrame(1000.0 + k * 0.05);
                    a.now = 1000.0 + k * 0.05;
                    for (auto& t : a.tabs)
                        for (auto& p : t.panes) p.shownAt = -10;
                    ImGuiIO& io = ImGui::GetIO();
                    burrow::glBackendNewFrame();
                    ImGui_ImplSDL3_NewFrame();
                    io.DisplaySize = ImVec2(float(fbW), float(fbH));
                    io.DisplayFramebufferScale = ImVec2(1, 1);
                    if (longStep) {
                        // Finger on the Documents row: down at frame 4, up at frame 26 (1.1 s later).
                        auto rr = a.rowRects.find(home + "/Documents");
                        if (k == 3 && rr != a.rowRects.end())
                            mouse = ImVec2((rr->second[0] + rr->second[2]) * 0.5f, (rr->second[1] + rr->second[3]) * 0.5f);
                        io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
                    }
                    io.AddMousePosEvent(mouse.x, mouse.y);
                    if (longStep && k == 4) io.AddMouseButtonEvent(0, true);
                    if (longStep && k == 26) io.AddMouseButtonEvent(0, false);
                    io.DeltaTime = 0.05f;
                    ImGui::NewFrame();
                    if (menuStep && k == 2) a.pendingMenu = "item";
                    if (mainMenuStep) {
                        // Open the main menu, then rest the pointer on "Sort by" so its submenu shows.
                        ImGuiContext& gc = *ImGui::GetCurrentContext();
                        if (k >= 4 && !gc.OpenPopupStack.empty() && gc.OpenPopupStack[0].Window) {
                            ImGuiWindow* mw = gc.OpenPopupStack[0].Window;
                            float rowY = mouse.y;  // where last frame drew the row
                            for (auto& r : rows)
                                if (r.label == "Sort by") rowY = (r.y0 + r.y1) * 0.5f;
                            mouse = ImVec2(mw->Pos.x + ui::D(80), rowY);
                            io.AddMousePosEvent(mouse.x, mouse.y);
                            // Phones expand the submenu in place on a tap (no hover there).
                            if (phoneSize && k == 6) io.AddMouseButtonEvent(0, true);
                            if (phoneSize && k == 7) io.AddMouseButtonEvent(0, false);
                        }
                        rows.clear();
                        ui::setMenuRowLog(&rows);
                    }
                    if (settingsStep) {
                        setRows.clear();
                        setSettingsRowLog(k == 39 ? &setRows : nullptr);
                    }
                    drawApp(a);
                    setSettingsRowLog(nullptr);
                    ui::setMenuRowLog(nullptr);
                    ImGui::Render();
                    burrow::gl.BindFramebuffer(GL_FRAMEBUFFER, fbo);
                    burrow::gl.Viewport(0, 0, fbW, fbH);
                    ImVec4 bg = ImGui::ColorConvertU32ToFloat4(ui::pal().bg);
                    burrow::gl.ClearColor(bg.x, bg.y, bg.z, 1);
                    burrow::gl.Clear(GL_COLOR_BUFFER_BIT);
                    burrow::glBackendRender(ImGui::GetDrawData());
                }
                std::vector<uint8_t> px(size_t(fbW) * fbH * 4), flip(px.size());
                burrow::gl.ReadPixels(0, 0, fbW, fbH, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
                size_t nonBg = 0;
                for (int y = 0; y < fbH; ++y) {
                    std::memcpy(&flip[size_t(y) * fbW * 4], &px[size_t(fbH - 1 - y) * fbW * 4], size_t(fbW) * 4);
                }
                uint32_t bgc = ui::pal().bg;
                for (size_t i = 0; i < flip.size(); i += 4) {
                    flip[i + 3] = 255;
                    uint32_t c = uint32_t(flip[i]) | uint32_t(flip[i + 1]) << 8 | uint32_t(flip[i + 2]) << 16 | 0xFF000000u;
                    if (c != bgc) ++nonBg;
                }
                std::string out = std::string(outDir) + "/" + name + ".png";
                bool ok = nonBg > 2000 && burrow::writePng(out, fbW, fbH, flip.data());
                if (mainMenuStep) ok &= checkMenuRows(rows, name);
                if (settingsStep) ok &= checkSettingsRows(setRows, name);
                if (a.crumbCut) {
                    std::printf("SELFTEST %s: the address bar cut the current folder name\n", name.c_str());
                    ok = false;
                }
                if (longStep) {
                    bool menuOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
                    bool stayed = a.pane().path == home;
                    if (!menuOpen || a.menuTarget != home + "/Documents" || !stayed) {
                        std::printf("SELFTEST %s: long press menu=%d target=%s stayed=%d\n", name.c_str(), int(menuOpen),
                                    a.menuTarget.c_str(), int(stayed));
                        ok = false;
                    }
                }
                std::printf("SELFTEST %s %s (%zu drawn px)\n", ok ? "PASS" : "FAIL", name.c_str(), nonBg);
                failures += ok ? 0 : 1;
                ++shots;
                a.thumbs.stop();
                a.quit = true;
            }
            burrow::gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
            burrow::gl.DeleteFramebuffers(1, &fbo);
            burrow::gl.DeleteTextures(1, &tex);
        }
    }
    std::printf("SELFTEST DONE shots=%d failures=%d\n", shots, failures);
    return failures == 0 ? 0 : 1;
}

}  // namespace app
