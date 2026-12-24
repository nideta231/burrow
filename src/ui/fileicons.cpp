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

namespace {
// The symbol printed on a document sheet. Simpler than kindGlyph where the kind glyph repeats the
// extension pill (picture_as_pdf spells "PDF") or turns into a blob at list size.
Icon sheetGlyph(FileKind k) {
    switch (k) {
        case FileKind::Pdf: return Icon::Article;
        case FileKind::Text: return Icon::Description;
        case FileKind::Other: return Icon::Draft;
        default: return kindGlyph(k);
    }
}
}  // namespace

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
            icon(dl, st.overlay, cx, (fy + y1) * 0.5f + s * 0.01f, gs, withAlpha(p.dark ? rgb(0x2A1E10) : rgb(0xFFFFFF), 0.55f * a), true);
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
        float w = s * 0.72f, h = s * 0.90f;
        float x0 = std::floor(cx - w * 0.5f), y0 = std::floor(cy - h * 0.5f), x1 = x0 + w, y1 = y0 + h;
        float fold = std::floor(w * 0.34f);
        float r = std::max(1.5f, s * 0.08f);
        bool big = s >= D(40);
        auto sheetPath = [&]() {
            dl->PathClear();
            dl->PathArcToFast(ImVec2(x0 + r, y0 + r), r, 6, 9);
            dl->PathLineTo(ImVec2(x1 - fold, y0));
            dl->PathLineTo(ImVec2(x1, y0 + fold));
            dl->PathArcToFast(ImVec2(x1 - r, y1 - r), r, 0, 3);
            dl->PathArcToFast(ImVec2(x0 + r, y1 - r), r, 3, 6);
        };
        if (big) {
            // Paper sheet tinted with the type colour, a coloured folded corner, the type symbol
            // and an extension pill.
            ImU32 paper = p.dark ? mix(rgb(0xE6E9EE, a), kc, 0.06f) : mix(rgb(0xFFFFFF, a), kc, 0.04f);
            ImU32 paperLow = mix(paper, rgb(0x000000, a), p.dark ? 0.07f : 0.04f);
            // Soft drop shadow in the sheet's own shape (a plain rectangle showed under the cut corner).
            float sh = std::max(1.0f, s * 0.025f);
            for (int k = 2; k >= 1; --k) {
                float o = sh * float(k);
                dl->PathClear();
                dl->PathArcToFast(ImVec2(x0 + r, y0 + r + o), r, 6, 9);
                dl->PathLineTo(ImVec2(x1 - fold, y0 + o));
                dl->PathLineTo(ImVec2(x1, y0 + fold + o));
                dl->PathArcToFast(ImVec2(x1 - r, y1 - r + o), r, 0, 3);
                dl->PathArcToFast(ImVec2(x0 + r, y1 - r + o), r, 3, 6);
                dl->PathFillConvex(withAlpha(p.shadow, (p.dark ? 0.30f : 0.07f) * a));
            }
            sheetPath();
            dl->PathFillConvex(paper);
            (void)paperLow;
            if (!p.dark) {
                sheetPath();
                dl->PathStroke(withAlpha(rgb(0xC9CED6), a), ImDrawFlags_Closed, std::max(1.0f, s * 0.012f));
            }
            // Folded corner: shadow under it, then the flap in the type colour.
            dl->AddTriangleFilled(ImVec2(x1 - fold, y0 + fold), ImVec2(x1, y0 + fold), ImVec2(x1 - fold * 0.25f, y0 + fold * 1.22f),
                                  withAlpha(rgb(0x000000), 0.10f * a));
            dl->PathClear();
            dl->PathLineTo(ImVec2(x1 - fold, y0));
            dl->PathLineTo(ImVec2(x1, y0 + fold));
            dl->PathLineTo(ImVec2(x1 - fold + r * 0.6f, y0 + fold));
            dl->PathArcToFast(ImVec2(x1 - fold + r * 0.6f, y0 + fold - r * 0.6f), r * 0.6f, 3, 6);
            dl->PathFillConvex(mix(kc, rgb(0xFFFFFF, a), 0.30f));
            // Type symbol (filled glyph) in the upper part.
            icon(dl, sheetGlyph(kind), cx, y0 + h * 0.42f, s * 0.38f / gS, kc, true);
            // Extension pill near the bottom, inside the sheet.
            std::string label = ext.empty() ? std::string(burrow::fs::kindLabel(kind)) : ext;
            for (char& c : label) c = char(std::toupper((unsigned char)c));
            if (label.size() > 4) label = label.substr(0, 4);
            float fsz = std::max(7.0f, s * 0.13f);
            ImVec2 ts = fontOf(Weight::Semi)->CalcTextSizeA(fsz, 1e9f, 0, label.c_str());
            float pw = std::min(w - s * 0.08f, ts.x + s * 0.12f), ph = fsz + s * 0.06f;
            float px0 = std::floor(cx - pw * 0.5f), py0 = std::floor(y1 - h * 0.10f - ph);
            dl->AddRectFilled(ImVec2(px0, py0), ImVec2(px0 + pw, py0 + ph), kc, ph * 0.3f);
            dl->AddText(fontOf(Weight::Semi), fsz, ImVec2(std::floor(cx - ts.x * 0.5f), std::floor(py0 + (ph - fsz) * 0.5f)),
                        withAlpha(rgb(0xFFFFFF), a), label.c_str());
        } else {
            // List sizes: a solid sheet in the type colour with a white symbol, so types tell apart
            // at a glance (a white sheet with a thin colour strip all looked the same).
            ImU32 body = kc;
            sheetPath();
            dl->PathFillConvex(body);
            dl->PathClear();
            dl->PathLineTo(ImVec2(x1 - fold, y0));
            dl->PathLineTo(ImVec2(x1, y0 + fold));
            dl->PathLineTo(ImVec2(x1 - fold, y0 + fold));
            dl->PathFillConvex(mix(kc, rgb(0xFFFFFF, a), 0.45f));
            if (s >= D(15))
                icon(dl, sheetGlyph(kind), cx, y0 + h * 0.58f, s * 0.60f / gS, withAlpha(rgb(0xFFFFFF), 0.95f * a), true);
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
