// Drawing entry points of the window (one ImGui frame).
#pragma once

#include "app/state.h"

namespace app {

void drawApp(App& a);                                                       // shell.cpp
void drawSidebar(App& a, float x0, float y0, float x1, float y1);           // sidebar.cpp
void drawPane(App& a, Tab& t, int index, float x0, float y0, float x1, float y1);  // fileview.cpp
void drawPreview(App& a, float x0, float y0, float x1, float y1);           // preview.cpp
void drawUsage(App& a, Tab& t, int index, float x0, float y0, float x1, float y1);  // usage.cpp
void drawDialogs(App& a);                                                   // dialogs.cpp
void drawItemMenu(App& a);                                                  // fileview.cpp
bool handleShortcuts(App& a);                                               // shell.cpp
void finishDrag(App& a);   // fileview.cpp: drops the dragged items on the target found this frame
void drawDragGhost(App& a);

// Shared bits of the layout.
float toolbarH();
float statusH();
bool narrow(const App& a);  // phone-sized window: single pane, drawer sidebar, compact toolbar

}  // namespace app
