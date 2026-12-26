// Dragging files out of the window into other apps. SDL3 can receive drops but has no way to start a
// drag, so this talks to the display server through SDL's own connection: wl_data_source on Wayland,
// XDND on X11.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct SDL_Window;

namespace dragout {

// The card shown at the pointer: premultiplied ARGB pixels. w and h are in window units, the pixel
// size is w * scale by h * scale. (offX, offY) is where the card sits relative to the pointer.
struct Icon {
    int w = 0, h = 0, scale = 1, offX = 0, offY = 0;
    std::vector<uint32_t> px;
};

enum class Backend { Off, Wayland, X11 };

void init(SDL_Window* window);
void shutdown();
Backend backend();
void pump();  // call once per event-loop round

// Wayland: the compositor runs the whole drag from here on, including over our own window, where it
// comes back as SDL drop events. X11: call this while the button is held and then track() each
// frame; Burrow keeps handling the drag while the pointer is over its own window.
bool begin(const std::vector<std::string>& paths, const Icon& icon);
bool active();  // the button is still held (Wayland: no drop and no cancel yet)

// X11 only. track(): true while the pointer is over something that is not our window.
bool track();
void release();  // the button went up outside our window: drop there
void cancel();   // Esc, or the drag ended inside our window

}  // namespace dragout
