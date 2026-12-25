// Burrow's look: palettes (dark/light + accent), fonts, drawing helpers and a tiny animation system.
// All sizes in this UI are written in dp and converted with D() (dp * display scale).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "imgui.h"
#include "ui/icons.h"

namespace ui {

extern float gS;  // physical pixels per dp
inline float D(float dp) { return dp * gS; }

struct Palette {
    bool dark = true;
    ImU32 bg, sidebar, surface, surface2, raised, border, borderSoft, text, text2, muted, faint;
    ImU32 accent, accentSoft, accentStrong, accentText, onAccent;
    ImU32 hover, pressed, selected, selectedHover, focusRing;
    ImU32 danger, dangerSoft, ok, warn, scrim, shadow, tooltip, tooltipText;
    ImU32 folder, folderBack;
};

const Palette& pal();
// mode: "dark", "light" or "system"; accent: an id from accents() or "#rrggbb".
void setTheme(const std::string& mode, const std::string& accent);
bool systemPrefersDark();
struct Accent {
    const char* id;
    const char* label;
    ImU32 color;
};
const std::vector<Accent>& accents();

ImU32 rgb(uint32_t hex, float alpha = 1.0f);  // 0xRRGGBB
ImU32 withAlpha(ImU32 c, float a);
ImU32 mix(ImU32 a, ImU32 b, float t);

// ---- type ----
namespace sz {
constexpr float caption = 11.5f, small = 12.5f, body = 13.5f, title = 15.5f, header = 19.0f, hero = 26.0f;
}
enum class Weight { Regular, Semi };
void initFonts();
ImFont* fontOf(Weight w);
ImFont* iconFont();
float textWidth(const std::string& s, Weight w = Weight::Regular, float sizeDp = sz::body);
float lineHeight(float sizeDp = sz::body);
void text(ImDrawList* dl, float x, float y, ImU32 c, const std::string& s, Weight w = Weight::Regular,
          float sizeDp = sz::body);
// Draws within maxW, adding "…" (end or middle). Returns true when it had to shorten.
bool textFit(ImDrawList* dl, float x, float y, float maxW, ImU32 c, const std::string& s,
             Weight w = Weight::Regular, float sizeDp = sz::body, bool middle = false);
std::string elide(const std::string& s, float maxW, Weight w, float sizeDp, bool middle);
// Splits `s` into lines no wider than maxW, at spaces (a word longer than a line is split by characters).
std::vector<std::string> wrapLines(const std::string& s, float maxW, Weight w = Weight::Regular, float sizeDp = sz::body);
// Draws wrapped text from (x, y); returns the number of lines (each lineHeight(sizeDp) tall).
int textWrap(ImDrawList* dl, float x, float y, float maxW, ImU32 c, const std::string& s, Weight w = Weight::Regular,
             float sizeDp = sz::body);
// Vertically centred text in [y0, y1].
void textMid(ImDrawList* dl, float x, float y0, float y1, ImU32 c, const std::string& s,
             Weight w = Weight::Regular, float sizeDp = sz::body, float maxW = 0);
// Highlights the parts of `s` that match any of `words` (case-insensitive) in the accent colour.
void textHighlighted(ImDrawList* dl, float x, float y, float maxW, ImU32 c, ImU32 hi, const std::string& s,
                     const std::vector<std::string>& words, Weight w = Weight::Regular, float sizeDp = sz::body);
// Material Symbols glyph centred on (cx, cy). filled: the solid variant, for selected / active states.
void icon(ImDrawList* dl, Icon ic, float cx, float cy, float sizeDp, ImU32 c, bool filled = false);

// ---- shapes ----
void rect(ImDrawList* dl, float x0, float y0, float x1, float y1, ImU32 c, float rDp = 0, ImDrawFlags f = 0);
void frame(ImDrawList* dl, float x0, float y0, float x1, float y1, ImU32 c, float rDp = 0, float tDp = 1);
void shadow(ImDrawList* dl, float x0, float y0, float x1, float y1, float rDp, float spreadDp = 16, float alpha = 0.35f);
void hline(ImDrawList* dl, float x0, float x1, float y, ImU32 c);
void vline(ImDrawList* dl, float x, float y0, float y1, ImU32 c);

// ---- animation (event-driven: the loop keeps drawing only while something moves) ----
void animFrame(double nowSec);
double nowSec();
float frameDt();
// Eases towards target (exponential, `speed` ~ 1/seconds). First call starts at `start` (default: target).
float anim(ImGuiID id, float target, float speed = 14.0f, float start = -1e9f);
float animKey(const char* key, float target, float speed = 14.0f, float start = -1e9f);
void animReset(ImGuiID id, float value);
void keepAnimating(double untilSec = 0);  // e.g. spinners, progress stripes
bool animating();
float easeOutCubic(float t);

}  // namespace ui
