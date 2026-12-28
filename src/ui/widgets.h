// Burrow's widgets: drawn with ImDrawList on top of ImGui's item/hover/focus system.
// Coordinates are absolute screen pixels; sizes are dp.
#pragma once

#include <string>
#include <vector>

#include "ui/theme.h"

namespace ui {

enum class ButtonKind { Primary, Secondary, Ghost, Danger };

void handCursor();                         // pointer cursor while the last item is hovered
void tooltip(const char* text, const char* shortcut = nullptr);  // after a short hover

bool iconButton(const char* id, float x, float y, Icon ic, const char* tip = nullptr, bool active = false,
                bool enabled = true, float boxDp = 32, float iconDp = 20, const char* shortcut = nullptr);
float buttonWidth(const char* label, Icon ic = Icon::None);
bool button(const char* id, float x, float y, float wPx, const char* label, ButtonKind kind = ButtonKind::Secondary,
            Icon ic = Icon::None, bool enabled = true, float hDp = 34);

float chipWidth(const char* label, Icon ic = Icon::None, bool dropdown = false);
bool chip(const char* id, float x, float y, const char* label, bool active, Icon ic = Icon::None, float hDp = 28,
          bool dropdown = false);  // dropdown: a chevron inside the chip (it opens a menu)

bool toggle(const char* id, float x, float y, bool& value);
bool checkbox(const char* id, float x, float y, bool& value, const char* label);
// Segmented control; returns true when the selection changed. Icons optional (Icon::None = text only).
bool segmented(const char* id, float x, float y, const std::vector<std::string>& labels, const std::vector<Icon>& icons,
               int& selected, float itemWDp = 0, float hDp = 30);

struct InputOpts {
    const char* hint = nullptr;
    Icon leading = Icon::None;
    bool clearButton = false;
    bool autofocus = false;     // take keyboard focus when it appears
    bool selectAll = false;     // select the whole text on focus
    bool selectStem = false;    // select the name without its extension (rename)
    bool enterSubmits = true;
    float hDp = 34;
    float radiusDp = 8;
    bool flat = false;          // no frame (embedded in a toolbar pill)
    bool escapeClears = false;  // first Esc clears the text, the second leaves the field
};
struct InputResult {
    bool changed = false, submitted = false, cancelled = false, active = false, focused = false, cleared = false;
};
InputResult textInput(const char* id, float x, float y, float wPx, std::string& value, const InputOpts& o = {});
void focusInput(const char* id);  // focus that input next frame

// Popup menus (context menus, overflow menus). Open with openMenu(); draw with beginMenu()/endMenu().
void openMenu(const char* id);
bool beginMenu(const char* id, float minWDp = 220);
bool menuItem(const char* label, Icon ic = Icon::None, const char* shortcut = nullptr, bool enabled = true,
              bool danger = false, bool checked = false, bool keepOpen = false);
bool menuSub(const char* label, Icon ic = Icon::None);  // a row that opens a nested menu (BeginMenu), same height as menuItem
float menuRowH();  // height of one menuItem / menuSub row in px
void menuSubEnd();
// Layout log for the self-test: every menu row's drawn box and ImGui hit box (px), per frame.
struct MenuRowLog {
    std::string label;
    float y0, y1;        // drawn row
    float hit0, hit1;    // ImGui item rect (what the pointer hits)
    float next;          // layout cursor after the row
    ImGuiID window;
};
void setMenuRowLog(std::vector<MenuRowLog>* log);  // nullptr = off
void menuHeader(const char* label);
void menuSeparator();
void endMenu();

// Centred modal dialog with title + close button. Returns false when not open.
void openDialog(const char* id);
bool beginDialog(const char* id, const char* title, float wDp, bool* open = nullptr, Icon ic = Icon::None);
void endDialog();
void closeCurrentDialog();

void progressBar(ImDrawList* dl, float x0, float y0, float x1, float hPx, float frac, bool indeterminate = false);
void spinner(ImDrawList* dl, float cx, float cy, float rPx, ImU32 c);
void badge(ImDrawList* dl, float x, float y, const std::string& s, ImU32 bg, ImU32 fg);  // pill with text

}  // namespace ui
