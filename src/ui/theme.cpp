#include "ui/theme.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

#include "font_icon.h"
#include "font_icon_fill.h"
#include "font_regular.h"
#include "font_semibold.h"
#include "imgui_internal.h"

namespace ui {

float gS = 1.0f;

namespace {
Palette gPal;
ImFont* gRegular = nullptr;
ImFont* gSemi = nullptr;
ImFont* gIcons = nullptr;
ImFont* gIconsFill = nullptr;  // filled glyphs: selected / active states

struct AnimSlot {
    float value;
    float target;
};
std::unordered_map<ImGuiID, AnimSlot> gAnim;
double gNow = 0, gPrev = 0;
float gDt = 0.016f;
bool gMoving = false, gMovingNext = false;
double gKeepUntil = 0;
}  // namespace

ImU32 rgb(uint32_t hex, float a) {
    return IM_COL32((hex >> 16) & 255, (hex >> 8) & 255, hex & 255, int(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f));
}

ImU32 withAlpha(ImU32 c, float a) {
    int base = int((c >> IM_COL32_A_SHIFT) & 255);
    return (c & ~IM_COL32_A_MASK) | (ImU32(std::clamp(int(base * a + 0.5f), 0, 255)) << IM_COL32_A_SHIFT);
}

ImU32 mix(ImU32 a, ImU32 b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    auto ch = [&](int s) {
        float x = float((a >> s) & 255), y = float((b >> s) & 255);
        return ImU32(int(x + (y - x) * t + 0.5f)) << s;
    };
    return ch(IM_COL32_R_SHIFT) | ch(IM_COL32_G_SHIFT) | ch(IM_COL32_B_SHIFT) | ch(IM_COL32_A_SHIFT);
}

const std::vector<Accent>& accents() {
    static const std::vector<Accent> a = {
        {"amber", "Amber", rgb(0xE9A15B)}, {"teal", "Teal", rgb(0x2FB3A2)}, {"blue", "Blue", rgb(0x4C8DF6)},
        {"violet", "Violet", rgb(0x9B7BF2)}, {"rose", "Rose", rgb(0xEC6F8C)}, {"green", "Green", rgb(0x5DBB6B)},
    };
    return a;
}

bool systemPrefersDark() { return SDL_GetSystemTheme() != SDL_SYSTEM_THEME_LIGHT; }

const Palette& pal() { return gPal; }

void setTheme(const std::string& mode, const std::string& accentId) {
    bool dark = mode == "dark" || (mode != "light" && systemPrefersDark());
    ImU32 acc = accents()[0].color;
    for (auto& a : accents())
        if (accentId == a.id) acc = a.color;
    if (accentId.size() == 7 && accentId[0] == '#') acc = rgb(uint32_t(std::strtoul(accentId.c_str() + 1, nullptr, 16)));
    Palette p;
    p.dark = dark;
    if (dark) {
        p.bg = rgb(0x111317);
        p.sidebar = rgb(0x15181D);
        p.surface = rgb(0x191C21);
        p.surface2 = rgb(0x20242B);
        p.raised = rgb(0x262A32);
        p.border = rgb(0x2B3038);
        p.borderSoft = rgb(0x22262D);
        p.text = rgb(0xE8EAEE);
        p.text2 = rgb(0xB3B8C2);
        p.muted = rgb(0x7D8490);
        p.faint = rgb(0x525865);
        p.hover = rgb(0xFFFFFF, 0.045f);
        p.pressed = rgb(0xFFFFFF, 0.08f);
        p.scrim = rgb(0x05060A, 0.55f);
        p.shadow = rgb(0x000000, 0.55f);
        p.tooltip = rgb(0x2E333C);
        p.tooltipText = rgb(0xF0F2F5);
        p.danger = rgb(0xEF6B6B);
        p.ok = rgb(0x5DBB6B);
        p.warn = rgb(0xE5B454);
    } else {
        p.bg = rgb(0xF5F5F2);
        p.sidebar = rgb(0xEDEDE9);
        p.surface = rgb(0xFFFFFF);
        p.surface2 = rgb(0xF3F3F0);
        p.raised = rgb(0xFFFFFF);
        p.border = rgb(0xDEDED9);
        p.borderSoft = rgb(0xE9E9E5);
        p.text = rgb(0x1B1D21);
        p.text2 = rgb(0x474C54);
        p.muted = rgb(0x80858D);
        p.faint = rgb(0xB4B7BC);
        p.hover = rgb(0x000000, 0.04f);
        p.pressed = rgb(0x000000, 0.075f);
        p.scrim = rgb(0x16181C, 0.35f);
        p.shadow = rgb(0x1A1C22, 0.22f);
        p.tooltip = rgb(0x24272D);
        p.tooltipText = rgb(0xF4F5F7);
        p.danger = rgb(0xD64545);
        p.ok = rgb(0x3E9B4D);
        p.warn = rgb(0xC58B1C);
    }
    p.accent = acc;
    p.accentSoft = withAlpha(acc, dark ? 0.16f : 0.14f);
    p.accentStrong = dark ? mix(acc, rgb(0xFFFFFF), 0.12f) : mix(acc, rgb(0x000000), 0.12f);
    p.accentText = dark ? mix(acc, rgb(0xFFFFFF), 0.25f) : mix(acc, rgb(0x000000), 0.28f);
    // Pick black or white on the accent by luminance.
    float lum = (0.2126f * ((acc >> IM_COL32_R_SHIFT) & 255) + 0.7152f * ((acc >> IM_COL32_G_SHIFT) & 255) +
                 0.0722f * ((acc >> IM_COL32_B_SHIFT) & 255)) / 255.0f;
    p.onAccent = lum > 0.6f ? rgb(0x15120E) : rgb(0xFFFFFF);
    p.selected = withAlpha(acc, dark ? 0.22f : 0.18f);
    p.selectedHover = withAlpha(acc, dark ? 0.30f : 0.25f);
    p.focusRing = withAlpha(acc, 0.85f);
    p.dangerSoft = withAlpha(p.danger, 0.14f);
    p.folder = acc;
    p.folderBack = dark ? mix(acc, rgb(0x000000), 0.35f) : mix(acc, rgb(0x000000), 0.18f);
    gPal = p;

    ImGuiStyle& st = ImGui::GetStyle();
    ImVec4* c = st.Colors;
    auto v = [](ImU32 x) { return ImGui::ColorConvertU32ToFloat4(x); };
    c[ImGuiCol_Text] = v(p.text);
    c[ImGuiCol_TextDisabled] = v(p.muted);
    c[ImGuiCol_WindowBg] = v(0);
    c[ImGuiCol_ChildBg] = v(0);
    c[ImGuiCol_PopupBg] = v(p.raised);
    c[ImGuiCol_Border] = v(p.border);
    c[ImGuiCol_FrameBg] = v(p.surface2);
    c[ImGuiCol_FrameBgHovered] = v(p.surface2);
    c[ImGuiCol_FrameBgActive] = v(p.surface2);
    c[ImGuiCol_ScrollbarBg] = v(0);
    c[ImGuiCol_ScrollbarGrab] = v(withAlpha(p.text, 0.22f));
    c[ImGuiCol_ScrollbarGrabHovered] = v(withAlpha(p.text, 0.38f));
    c[ImGuiCol_ScrollbarGrabActive] = v(withAlpha(p.accent, 0.8f));
    c[ImGuiCol_TextSelectedBg] = v(withAlpha(acc, 0.35f));
    c[ImGuiCol_NavCursor] = v(0);
    c[ImGuiCol_ModalWindowDimBg] = v(p.scrim);
    c[ImGuiCol_Header] = v(p.selected);
    c[ImGuiCol_HeaderHovered] = v(p.hover);
    c[ImGuiCol_HeaderActive] = v(p.pressed);
    c[ImGuiCol_Button] = v(p.surface2);
    c[ImGuiCol_ButtonHovered] = v(p.raised);
    c[ImGuiCol_ButtonActive] = v(p.pressed);
    c[ImGuiCol_CheckMark] = v(p.accent);
    c[ImGuiCol_SliderGrab] = v(p.accent);
    c[ImGuiCol_SliderGrabActive] = v(p.accentStrong);
    c[ImGuiCol_InputTextCursor] = v(p.accent);
}

void initFonts() {
    ImGuiIO& io = ImGui::GetIO();
    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = false;
    cfg.OversampleH = 2;
    gRegular = io.Fonts->AddFontFromMemoryTTF((void*)kFontRegular, int(kFontRegular_size), 16.0f, &cfg);
    ImFontConfig ic;
    ic.FontDataOwnedByAtlas = false;
    ic.MergeMode = true;
    ic.GlyphOffset = ImVec2(0, 3.5f);
    // Icons merged into the text fonts so a label can carry an icon glyph inline.
    io.Fonts->AddFontFromMemoryTTF((void*)kFontIcon, int(kFontIcon_size), 16.0f, &ic);
    ImFontConfig sc;
    sc.FontDataOwnedByAtlas = false;
    gSemi = io.Fonts->AddFontFromMemoryTTF((void*)kFontSemiBold, int(kFontSemiBold_size), 16.0f, &sc);
    ImFontConfig ic2;
    ic2.FontDataOwnedByAtlas = false;
    gIcons = io.Fonts->AddFontFromMemoryTTF((void*)kFontIcon, int(kFontIcon_size), 16.0f, &ic2);
    ImFontConfig ic3;
    ic3.FontDataOwnedByAtlas = false;
    gIconsFill = io.Fonts->AddFontFromMemoryTTF((void*)kFontIconFill, int(kFontIconFill_size), 16.0f, &ic3);
    io.FontDefault = gRegular;
}

ImFont* fontOf(Weight w) { return w == Weight::Semi ? gSemi : gRegular; }
ImFont* iconFont() { return gIcons; }

float textWidth(const std::string& s, Weight w, float sizeDp) {
    return fontOf(w)->CalcTextSizeA(D(sizeDp), 1e9f, 0, s.c_str(), s.c_str() + s.size()).x;
}

float lineHeight(float sizeDp) { return D(sizeDp) * 1.25f; }

void text(ImDrawList* dl, float x, float y, ImU32 c, const std::string& s, Weight w, float sizeDp) {
    dl->AddText(fontOf(w), D(sizeDp), ImVec2(std::floor(x), std::floor(y)), c, s.c_str(), s.c_str() + s.size());
}

namespace {
// Byte offset of the previous UTF-8 character start before `i`.
size_t prevChar(const std::string& s, size_t i) {
    if (i == 0) return 0;
    --i;
    while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) --i;
    return i;
}
size_t nextChar(const std::string& s, size_t i) {
    if (i >= s.size()) return s.size();
    ++i;
    while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
    return i;
}
}  // namespace

std::string elide(const std::string& s, float maxW, Weight w, float sizeDp, bool middle) {
    if (maxW <= 0) return "";
    if (textWidth(s, w, sizeDp) <= maxW) return s;
    const std::string ell = "\xE2\x80\xA6";
    if (!middle) {
        size_t lo = 0, hi = s.size();
        // Binary search on byte length, then snap to a character boundary.
        while (lo < hi) {
            size_t mid = (lo + hi + 1) / 2;
            size_t cut = mid;
            while (cut > 0 && cut < s.size() && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
            if (textWidth(s.substr(0, cut) + ell, w, sizeDp) <= maxW) lo = mid;
            else hi = mid - 1;
        }
        size_t cut = lo;
        while (cut > 0 && cut < s.size() && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
        return s.substr(0, cut) + ell;
    }
    // Middle: keep the end (extension, numbers) visible: "very-long-na…-v2.tar.gz".
    size_t a = s.size() / 2, b = s.size() / 2;
    std::string cand;
    while (a > 0) {
        cand = s.substr(0, a) + ell + s.substr(b);
        if (textWidth(cand, w, sizeDp) <= maxW) return cand;
        if ((s.size() - b) > a / 2 + 1 && b < s.size()) b = nextChar(s, b);
        else a = prevChar(s, a);
        if (b >= s.size()) b = s.size();
    }
    return ell;
}

std::vector<std::string> wrapLines(const std::string& s, float maxW, Weight w, float sizeDp) {
    std::vector<std::string> lines;
    std::string cur;
    size_t i = 0;
    while (i < s.size()) {
        size_t sp = s.find(' ', i);
        std::string word = s.substr(i, sp == std::string::npos ? std::string::npos : sp - i);
        i = sp == std::string::npos ? s.size() : sp + 1;
        std::string cand = cur.empty() ? word : cur + " " + word;
        if (textWidth(cand, w, sizeDp) <= maxW || cand == word) {
            cur = cand;
        } else {
            lines.push_back(cur);
            cur = word;
        }
        // A single word wider than the line: split it by characters.
        while (maxW > 0 && textWidth(cur, w, sizeDp) > maxW && cur.size() > 1) {
            size_t cut = cur.size();
            while (cut > 1 && textWidth(cur.substr(0, cut), w, sizeDp) > maxW) cut = prevChar(cur, cut);
            if (cut == 0) cut = nextChar(cur, 0);
            lines.push_back(cur.substr(0, cut));
            cur = cur.substr(cut);
        }
    }
    if (!cur.empty() || lines.empty()) lines.push_back(cur);
    return lines;
}

int textWrap(ImDrawList* dl, float x, float y, float maxW, ImU32 c, const std::string& s, Weight w, float sizeDp) {
    std::vector<std::string> lines = wrapLines(s, maxW, w, sizeDp);
    for (size_t k = 0; k < lines.size(); ++k) text(dl, x, y + float(k) * lineHeight(sizeDp), c, lines[k], w, sizeDp);
    return int(lines.size());
}

bool textFit(ImDrawList* dl, float x, float y, float maxW, ImU32 c, const std::string& s, Weight w, float sizeDp,
             bool middle) {
    std::string e = elide(s, maxW, w, sizeDp, middle);
    text(dl, x, y, c, e, w, sizeDp);
    return e.size() != s.size();
}

void textMid(ImDrawList* dl, float x, float y0, float y1, ImU32 c, const std::string& s, Weight w, float sizeDp,
             float maxW) {
    float h = D(sizeDp);
    float y = y0 + (y1 - y0 - h) * 0.5f - D(0.5f);
    if (maxW > 0) textFit(dl, x, y, maxW, c, s, w, sizeDp);
    else text(dl, x, y, c, s, w, sizeDp);
}

void textHighlighted(ImDrawList* dl, float x, float y, float maxW, ImU32 c, ImU32 hi, const std::string& s0,
                     const std::vector<std::string>& words, Weight w, float sizeDp) {
    std::string s = elide(s0, maxW, w, sizeDp, false);
    std::vector<char> mark(s.size(), 0);
    std::string low = s;
    for (char& ch : low) ch = char(std::tolower((unsigned char)ch));
    for (const std::string& wd : words) {
        if (wd.empty()) continue;
        size_t p = 0;
        while ((p = low.find(wd, p)) != std::string::npos) {
            for (size_t k = p; k < p + wd.size() && k < mark.size(); ++k) mark[k] = 1;
            p += wd.size();
        }
    }
    float cx = x;
    size_t i = 0;
    while (i < s.size()) {
        size_t j = i;
        while (j < s.size() && mark[j] == mark[i]) ++j;
        std::string part = s.substr(i, j - i);
        if (mark[i]) {
            float pw = textWidth(part, w, sizeDp);
            rect(dl, cx - D(1), y - D(1), cx + pw + D(1), y + D(sizeDp) + D(3), withAlpha(hi, 0.18f), 3);
            text(dl, cx, y, hi, part, Weight::Semi, sizeDp);
            cx += textWidth(part, Weight::Semi, sizeDp);
        } else {
            text(dl, cx, y, c, part, w, sizeDp);
            cx += textWidth(part, w, sizeDp);
        }
        i = j;
    }
}

void icon(ImDrawList* dl, Icon ic, float cx, float cy, float sizeDp, ImU32 c, bool filled) {
    if (ic == Icon::None) return;
    const char* g = iconUtf8(ic);
    float px = D(sizeDp);
    ImFont* f = filled && gIconsFill ? gIconsFill : gIcons;
    ImVec2 sz = f->CalcTextSizeA(px, 1e9f, 0, g);
    dl->AddText(f, px, ImVec2(std::floor(cx - sz.x * 0.5f + 0.5f), std::floor(cy - px * 0.5f + 0.5f)), c, g);
}

void rect(ImDrawList* dl, float x0, float y0, float x1, float y1, ImU32 c, float rDp, ImDrawFlags f) {
    if ((c >> IM_COL32_A_SHIFT) == 0) return;
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), c, D(rDp), f);
}

void frame(ImDrawList* dl, float x0, float y0, float x1, float y1, ImU32 c, float rDp, float tDp) {
    float h = D(tDp) * 0.5f;
    dl->AddRect(ImVec2(x0 + h, y0 + h), ImVec2(x1 - h, y1 - h), c, D(rDp), 0, D(tDp));
}

void shadow(ImDrawList* dl, float x0, float y0, float x1, float y1, float rDp, float spreadDp, float a) {
    // Layered rounded rects approximate a soft drop shadow without a blur pass.
    const int steps = 8;
    for (int i = steps; i >= 1; --i) {
        float t = float(i) / steps;
        float g = D(spreadDp) * t;
        float al = a * (1.0f - t) * (1.0f - t) * 0.45f;
        dl->AddRectFilled(ImVec2(x0 - g, y0 - g + D(spreadDp) * 0.25f), ImVec2(x1 + g, y1 + g + D(spreadDp) * 0.35f),
                          withAlpha(gPal.shadow, al), D(rDp) + g);
    }
}

void hline(ImDrawList* dl, float x0, float x1, float y, ImU32 c) {
    dl->AddRectFilled(ImVec2(x0, std::floor(y)), ImVec2(x1, std::floor(y) + std::max(1.0f, std::floor(D(1)))), c);
}

void vline(ImDrawList* dl, float x, float y0, float y1, ImU32 c) {
    dl->AddRectFilled(ImVec2(std::floor(x), y0), ImVec2(std::floor(x) + std::max(1.0f, std::floor(D(1))), y1), c);
}

// ---- animation ----

void animFrame(double now) {
    gPrev = gNow == 0 ? now - 0.016 : gNow;
    gNow = now;
    gDt = float(std::clamp(gNow - gPrev, 0.001, 0.05));  // clamp after idle gaps
    gMoving = gMovingNext;
    gMovingNext = false;
}

double nowSec() { return gNow; }
float frameDt() { return gDt; }

float anim(ImGuiID id, float target, float speed, float start) {
    auto it = gAnim.find(id);
    if (it == gAnim.end()) {
        float v = start > -1e8f ? start : target;
        gAnim.emplace(id, AnimSlot{v, target});
        if (v != target) gMovingNext = true;
        return v;
    }
    AnimSlot& s = it->second;
    s.target = target;
    float k = 1.0f - std::exp(-speed * gDt);
    s.value += (target - s.value) * k;
    if (std::fabs(target - s.value) < 0.002f * std::max(1.0f, std::fabs(target))) s.value = target;
    else gMovingNext = true;
    return s.value;
}

float animKey(const char* key, float target, float speed, float start) {
    return anim(ImHashStr(key), target, speed, start);
}

void animReset(ImGuiID id, float value) { gAnim[id] = AnimSlot{value, value}; }

void keepAnimating(double until) {
    if (until <= 0) gMovingNext = true;
    else gKeepUntil = std::max(gKeepUntil, until);
}

bool animating() { return gMovingNext || gMoving || gNow < gKeepUntil; }

float easeOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

}  // namespace ui
