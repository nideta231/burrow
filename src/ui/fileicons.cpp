#include "ui/fileicons.h"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "ui/theme.h"

using burrow::fs::FileKind;

namespace ui {

ImU32 kindColor(FileKind k) {
    switch (k) {
        case FileKind::Folder: return pal().folder;
        case FileKind::Image: return rgb(0x45A9E4);
        case FileKind::Video: return rgb(0xE5675C);
        case FileKind::Audio: return rgb(0xB27BE8);
        case FileKind::Archive: return rgb(0xD5A03C);
        case FileKind::Pdf: return rgb(0xE0533F);
        case FileKind::Document: return rgb(0x4C8DF6);
        case FileKind::Spreadsheet: return rgb(0x3BAA67);
        case FileKind::Presentation: return rgb(0xE8873A);
        case FileKind::Code: return rgb(0x39B3A0);
        case FileKind::Text: return rgb(0x8E97A4);
        case FileKind::Executable: return rgb(0x7D86F2);
        case FileKind::Font: return rgb(0xC39B72);
        case FileKind::DiskImage: return rgb(0x8EA0B4);
        case FileKind::Other: return rgb(0x8A919C);
    }
    return rgb(0x8A919C);
}

Icon kindGlyph(FileKind k) {
    switch (k) {
        case FileKind::Folder: return Icon::Folder;
        case FileKind::Image: return Icon::Image;
        case FileKind::Video: return Icon::Movie;
        case FileKind::Audio: return Icon::MusicNote;
        case FileKind::Archive: return Icon::FolderZip;
        case FileKind::Pdf: return Icon::PictureAsPdf;
        case FileKind::Document: return Icon::Article;
        case FileKind::Spreadsheet: return Icon::TableChart;
        case FileKind::Presentation: return Icon::Slideshow;
        case FileKind::Code: return Icon::Code;
        case FileKind::Text: return Icon::TextSnippet;
        case FileKind::Executable: return Icon::Terminal;
        case FileKind::Font: return Icon::Label;
        case FileKind::DiskImage: return Icon::Storage;
        case FileKind::Other: return Icon::Draft;
    }
    return Icon::Draft;
}

Icon placeGlyph(const std::string& name, const std::string& path) {
    std::string n = name;
    for (char& c : n) c = char(std::tolower((unsigned char)c));
    if (n == "downloads") return Icon::Download;
    if (n == "pictures" || n == "photos" || n == "screenshots") return Icon::Image;
    if (n == "music") return Icon::MusicNote;
    if (n == "videos" || n == "movies") return Icon::Movie;
    if (n == "documents") return Icon::Article;
    if (n == "desktop") return Icon::DesktopWindows;
    if (n == "workspace" || n == "projects" || n == "code" || n == "src" || n == "dev") return Icon::Code;
    if (n == "games") return Icon::RocketLaunch;
    if (n == ".git") return Icon::History;
    if (n == "node_modules") return Icon::Inventory2;
    return Icon::None;
}

void drawFileIcon(ImDrawList* dl, float cx, float cy, float s, FileKind kind, const std::string& ext,
                  const IconStyle& st, ImTextureID tex, float texAspect) {
    const Palette& p = pal();
    float a = st.hidden ? 0.5f : 1.0f;
    if (kind == FileKind::Folder) {
        float w = s * 0.92f, h = s * 0.72f;
        float x0 = cx - w * 0.5f, y0 = cy - h * 0.5f + s * 0.02f, x1 = x0 + w, y1 = y0 + h;
        float r = std::max(1.5f, s * 0.07f);
        ImU32 back = withAlpha(p.folderBack, a), front = withAlpha(p.folder, a);
        // Back plate with the tab.
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + w * 0.42f, y0 + h * 0.3f), back, r, ImDrawFlags_RoundCornersTop);
        dl->AddRectFilled(ImVec2(x0, y0 + h * 0.12f), ImVec2(x1, y1), back, r);
        // Front panel; opens (shears down) while something is dragged over it.
        float lift = st.open ? h * 0.12f : 0.0f;
        float fy = y0 + h * 0.26f + lift;
        dl->AddRectFilledMultiColor(ImVec2(x0, fy + r), ImVec2(x1, y1 - r), mix(front, rgb(0xFFFFFF, a), 0.10f),
                                    mix(front, rgb(0xFFFFFF, a), 0.10f), front, front);
        dl->AddRectFilled(ImVec2(x0, fy), ImVec2(x1, fy + r * 2), mix(front, rgb(0xFFFFFF, a), 0.10f), r,
                          ImDrawFlags_RoundCornersTop);
        dl->AddRectFilled(ImVec2(x0, y1 - r * 2), ImVec2(x1, y1), front, r, ImDrawFlags_RoundCornersBottom);
        // Light edge on top of the front panel.
        dl->AddLine(ImVec2(x0 + r, fy + 0.5f), ImVec2(x1 - r, fy + 0.5f), withAlpha(rgb(0xFFFFFF), 0.28f * a), std::max(1.0f, s * 0.02f));
        if (st.overlay != Icon::None && s >= D(28)) {
            float gs = s * 0.34f / gS;
            icon(dl, st.overlay, cx, (fy + y1) * 0.5f + s * 0.01f, gs, withAlpha(p.dark ? rgb(0x2A1E10) : rgb(0xFFFFFF), 0.55f * a));
        }
    } else if (tex) {
        float maxW = s * 0.96f, maxH = s * 0.86f;
        float w = maxW, h = maxW / std::max(0.05f, texAspect);
        if (h > maxH) {
            h = maxH;
            w = maxH * texAspect;
        }
        float x0 = cx - w * 0.5f, y0 = cy - h * 0.5f;
        float r = std::max(2.0f, s * 0.04f);
        dl->AddRectFilled(ImVec2(x0 - 1, y0 - 1), ImVec2(x0 + w + 1, y0 + h + 2), withAlpha(p.shadow, 0.35f), r);
        dl->AddImageRounded(ImTextureRef(tex), ImVec2(x0, y0), ImVec2(x0 + w, y0 + h), ImVec2(0, 0), ImVec2(1, 1),
                            IM_COL32(255, 255, 255, int(255 * a)), r);
        dl->AddRect(ImVec2(x0, y0), ImVec2(x0 + w, y0 + h), withAlpha(rgb(0xFFFFFF), 0.10f), r);
    } else {
        ImU32 kc = withAlpha(kindColor(kind), a);
        float w = s * 0.70f, h = s * 0.88f;
        float x0 = cx - w * 0.5f, y0 = cy - h * 0.5f, x1 = x0 + w, y1 = y0 + h;
        float fold = w * 0.30f;
        float r = std::max(1.5f, s * 0.06f);
        ImU32 sheet = withAlpha(p.dark ? rgb(0xE9ECF1) : rgb(0xFFFFFF), a);
        ImU32 edge = withAlpha(p.dark ? rgb(0x000000, 0.0f) : rgb(0xC9CCD2), a);
        // Sheet minus the folded corner.
        dl->PathClear();
        dl->PathLineTo(ImVec2(x0 + r, y0));
        dl->PathLineTo(ImVec2(x1 - fold, y0));
        dl->PathLineTo(ImVec2(x1, y0 + fold));
        dl->PathLineTo(ImVec2(x1, y1 - r));
        dl->PathArcToFast(ImVec2(x1 - r, y1 - r), r, 0, 3);
        dl->PathArcToFast(ImVec2(x0 + r, y1 - r), r, 3, 6);
        dl->PathArcToFast(ImVec2(x0 + r, y0 + r), r, 6, 9);
        dl->PathFillConvex(sheet);
        if (!p.dark) {
            dl->PathLineTo(ImVec2(x0 + r, y0));
            dl->PathLineTo(ImVec2(x1 - fold, y0));
            dl->PathLineTo(ImVec2(x1, y0 + fold));
            dl->PathLineTo(ImVec2(x1, y1 - r));
            dl->PathArcToFast(ImVec2(x1 - r, y1 - r), r, 0, 3);
            dl->PathArcToFast(ImVec2(x0 + r, y1 - r), r, 3, 6);
            dl->PathArcToFast(ImVec2(x0 + r, y0 + r), r, 6, 9);
            dl->PathStroke(edge, ImDrawFlags_Closed, 1.0f);
        }
        // Folded corner.
        dl->AddTriangleFilled(ImVec2(x1 - fold, y0), ImVec2(x1 - fold, y0 + fold), ImVec2(x1, y0 + fold), mix(kc, sheet, 0.35f));
        if (s >= D(40)) {
            // Big: coloured band with the extension, plus the kind glyph above it.
            float bandH = h * 0.26f;
            float by0 = y1 - bandH - h * 0.12f;
            dl->AddRectFilled(ImVec2(x0 - s * 0.06f, by0), ImVec2(x0 + w * 0.86f, by0 + bandH), kc, r * 0.8f);
            std::string label = ext.empty() ? std::string(burrow::fs::kindLabel(kind)) : ext;
            for (char& c : label) c = char(std::toupper((unsigned char)c));
            if (label.size() > 5) label = label.substr(0, 5);
            float fsz = std::min(bandH * 0.62f, s * 0.15f);
            ImVec2 ts = fontOf(Weight::Semi)->CalcTextSizeA(fsz, 1e9f, 0, label.c_str());
            float tx = x0 - s * 0.06f + (w * 0.92f - ts.x) * 0.5f;
            dl->AddText(fontOf(Weight::Semi), fsz, ImVec2(std::floor(tx), std::floor(by0 + (bandH - fsz) * 0.5f)),
                        withAlpha(rgb(0xFFFFFF), a), label.c_str());
            icon(dl, kindGlyph(kind), cx - w * 0.04f, y0 + h * 0.34f, s * 0.30f / gS, withAlpha(kc, 0.9f));
        } else {
            // Small: a coloured glyph-free badge strip keeps rows calm.
            float bh = std::max(2.0f, h * 0.22f);
            dl->AddRectFilled(ImVec2(x0, y1 - bh - h * 0.14f), ImVec2(x1, y1 - h * 0.14f), kc);
        }
    }
    if (st.link) {
        float bs = std::max(D(9), s * 0.32f);
        float bx = cx - s * 0.5f + bs * 0.5f, by = cy + s * 0.5f - bs * 0.5f;
        dl->AddCircleFilled(ImVec2(bx, by), bs * 0.5f, p.surface);
        icon(dl, Icon::Link, bx, by, bs * 0.8f / gS, p.text2);
    }
}

}  // namespace ui
