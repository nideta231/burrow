// Drawing entry points of the window (one ImGui frame).
#pragma once

#include "app/state.h"

union SDL_Event;

namespace app {

void drawApp(App& a);                                                       // shell.cpp
void drawSidebar(App& a, float x0, float y0, float x1, float y1);           // sidebar.cpp
void drawPane(App& a, Tab& t, int index, float x0, float y0, float x1, float y1);  // fileview.cpp
void drawPreview(App& a, float x0, float y0, float x1, float y1);           // preview.cpp
void drawUsage(App& a, Tab& t, int index, float x0, float y0, float x1, float y1);  // usage.cpp
void drawDialogs(App& a);                                                   // dialogs.cpp
void columnMenuItems(App& a, Pane& p);                                      // fileview.cpp
void drawItemMenu(App& a);                                                  // fileview.cpp
bool handleShortcuts(App& a);                                               // shell.cpp
void drawDragGhost(App& a);                                                 // dnd.cpp
void finishDrag(App& a);           // dnd.cpp: drops the dragged items on the target found this frame
void cancelDrag(App& a);           // Esc while dragging
void dragEvent(App& a, const SDL_Event& e);  // SDL drop events: another app's drag, or our own on Wayland
void dragBeforeFrame(App& a);      // after the backend's NewFrame: gives ImGui the pointer of a system drag
void dragAfterFrame(App& a);       // after rendering: offers a drag that has just begun to other apps

// Shared bits of the layout.
float toolbarH();
float statusH();
bool narrow(const App& a);  // phone-sized window: single pane, drawer sidebar, compact toolbar
// Finger input: BURROW_TOUCH=1, or the last pointer event came from a touchscreen (long press = right
// click, drag scrolls instead of starting a rubber band or a file drag).
bool touchInput(const App& a);                                              // fileview.cpp

// Self-test layout log of the settings dialog: one entry per row (dialogs.cpp).
struct SettingsRowLog {
    std::string title;
    float textRight, textBottom, ctrlX0, ctrlY0, ctrlX1, ctrlY1, rowTop, rowBottom;
};
void setSettingsRowLog(std::vector<SettingsRowLog>* log);

}  // namespace app
