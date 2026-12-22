// File and folder icons drawn as vectors (no image assets): a tabbed folder in the accent colour,
// and a folded sheet with a coloured type badge ("PDF", "ZIP") for files.
#pragma once

#include <string>

#include "fs/mime.h"
#include "imgui.h"
#include "ui/icons.h"

namespace ui {

ImU32 kindColor(burrow::fs::FileKind k);
Icon kindGlyph(burrow::fs::FileKind k);
Icon placeGlyph(const std::string& folderName, const std::string& path);  // Downloads -> download, ...

struct IconStyle {
    bool hidden = false;   // dimmed
    bool link = false;     // small arrow badge
    bool open = false;     // drop target hover: folder opens a little
    Icon overlay = Icon::None;  // special folder glyph
};

// Draws a file or folder icon centred in the square (cx, cy, sizePx). `tex` (optional) is a
// thumbnail drawn instead of the sheet, with its aspect ratio kept.
void drawFileIcon(ImDrawList* dl, float cx, float cy, float sizePx, burrow::fs::FileKind kind,
                  const std::string& ext, const IconStyle& st = {}, ImTextureID tex = 0, float texAspect = 1.0f);

}  // namespace ui
