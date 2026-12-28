#include "ui/widgets.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

#include "imgui_internal.h"

namespace ui {

namespace {
// Widgets are placed at absolute positions; they leave the layout cursor where it was, so dialogs
// lay out rows with explicit advances and nothing is counted twice.
struct KeepCursor {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ~KeepCursor() { ImGui::SetCursorScreenPos(p); }
};
}  // namespace

void handCursor() {
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
}

void tooltip(const char* text, const char* shortcut) {
    if (!text || !ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_NoSharedDelay)) return;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(D(8), D(5)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, D(6));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, pal().tooltip);
    ImGui::PushStyleColor(ImGuiCol_Text, pal().tooltipText);
    if (ImGui::BeginTooltip()) {
        ImGui::PushFont(fontOf(Weight::Regular), D(sz::small) / ImGui::GetStyle().FontScaleDpi);
        ImGui::TextUnformatted(text);
        if (shortcut) {
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, withAlpha(pal().tooltipText, 0.6f));
            ImGui::TextUnformatted(shortcut);
            ImGui::PopStyleColor();
        }
        ImGui::PopFont();
        ImGui::EndTooltip();
    }
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
}

bool iconButton(const char* id, float x, float y, Icon ic, const char* tip, bool active, bool enabled, float boxDp,
                float iconDp, const char* shortcut) {
    KeepCursor keep;
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::PushID(id);
    if (!enabled) ImGui::BeginDisabled();
    bool clicked = ImGui::InvisibleButton("##ib", ImVec2(D(boxDp), D(boxDp)));
    bool hov = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled), held = ImGui::IsItemActive();
    if (!enabled) ImGui::EndDisabled();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float h = anim(ImGui::GetID("h"), (hov && enabled) ? 1.0f : 0.0f, 18.0f);
    const Palette& p = pal();
    ImU32 bg = active ? p.accentSoft : withAlpha(held ? p.pressed : p.hover, h);
    float r = D(boxDp) * 0.28f;
    if (active || h > 0.01f) dl->AddRectFilled(ImVec2(x, y), ImVec2(x + D(boxDp), y + D(boxDp)), bg, r);
    ImU32 col = !enabled ? p.faint : active ? p.accentText : mix(p.text2, p.text, h);
    float press = held ? 0.92f : 1.0f;
    icon(dl, ic, x + D(boxDp) * 0.5f, y + D(boxDp) * 0.5f, iconDp * press, col, active);
    if (enabled) handCursor();
    tooltip(tip, shortcut);
    ImGui::PopID();
    return clicked && enabled;
}

float buttonWidth(const char* label, Icon ic) {
    float w = textWidth(label, Weight::Semi, sz::body) + D(28);
    if (ic != Icon::None) w += D(24);
    return w;
}

bool button(const char* id, float x, float y, float w, const char* label, ButtonKind kind, Icon ic, bool enabled,
            float hDp) {
    KeepCursor keep;
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::PushID(id);
    if (!enabled) ImGui::BeginDisabled();
    bool clicked = ImGui::InvisibleButton("##b", ImVec2(w, D(hDp)));
    bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    bool focused = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
    if (!enabled) ImGui::EndDisabled();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& p = pal();
    float h = anim(ImGui::GetID("h"), hov ? 1.0f : 0.0f, 18.0f);
    ImU32 bg, fg, border = 0;
    switch (kind) {
        case ButtonKind::Primary:
            bg = mix(p.accent, p.accentStrong, h);
            fg = p.onAccent;
            break;
        case ButtonKind::Danger:
            bg = mix(p.danger, mix(p.danger, rgb(0x000000), 0.15f), h);
            fg = rgb(0xFFFFFF);
            break;
        case ButtonKind::Ghost:
            bg = withAlpha(p.hover, h * 1.4f);
            fg = p.text;
            break;
        default:
            bg = mix(p.surface2, p.raised, h);
            fg = p.text;
            border = p.border;
    }
    if (!enabled) {
        bg = withAlpha(bg, 0.45f);
        fg = withAlpha(fg, 0.5f);
    }
    if (held) bg = mix(bg, rgb(0x000000), 0.12f);
    float r = D(8);
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + D(hDp)), bg, r);
    if (border) dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + D(hDp)), border, r);
    if (focused) dl->AddRect(ImVec2(x - D(2), y - D(2)), ImVec2(x + w + D(2), y + D(hDp) + D(2)), p.focusRing, r + D(2), 0, D(1.5f));
    float lw = textWidth(label, Weight::Semi, sz::body) + (ic != Icon::None ? D(24) : 0);
    float cx = x + (w - lw) * 0.5f;
    if (ic != Icon::None) {
        icon(dl, ic, cx + D(9), y + D(hDp) * 0.5f, 18, fg);
        cx += D(24);
    }
    textMid(dl, cx, y, y + D(hDp), fg, label, Weight::Semi, sz::body);
    if (enabled) handCursor();
    ImGui::PopID();
    return clicked && enabled;
}

float chipWidth(const char* label, Icon ic, bool dropdown) {
    return textWidth(label, Weight::Regular, sz::small) + D(22) + (ic != Icon::None ? D(20) : 0) + (dropdown ? D(16) : 0);
}

bool chip(const char* id, float x, float y, const char* label, bool active, Icon ic, float hDp, bool dropdown) {
    KeepCursor keep;
    float w = chipWidth(label, ic, dropdown);
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::PushID(id);
    bool clicked = ImGui::InvisibleButton("##c", ImVec2(w, D(hDp)));
    bool hov = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& p = pal();
    float a = anim(ImGui::GetID("a"), active ? 1.0f : 0.0f, 16.0f);
    float h = anim(ImGui::GetID("h"), hov ? 1.0f : 0.0f, 18.0f);
    ImU32 bg = mix(mix(p.surface2, p.raised, h), p.accentSoft, a);
    ImU32 fg = mix(p.text2, p.accentText, a);
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + D(hDp)), bg, D(hDp) * 0.5f);
    dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + D(hDp)), mix(p.border, withAlpha(p.accent, 0.5f), a), D(hDp) * 0.5f);
    float tx = x + D(11);
    if (ic != Icon::None) {
        icon(dl, ic, tx + D(7), y + D(hDp) * 0.5f, 16, fg, active);
        tx += D(20);
    }
    textMid(dl, tx, y, y + D(hDp), fg, label, active ? Weight::Semi : Weight::Regular, sz::small);
    if (dropdown) icon(dl, Icon::ExpandMore, x + w - D(14), y + D(hDp) * 0.5f, 15, fg);
    handCursor();
    ImGui::PopID();
    return clicked;
}

bool toggle(const char* id, float x, float y, bool& v) {
    KeepCursor keep;
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::PushID(id);
    float w = D(38), h = D(22);
    bool clicked = ImGui::InvisibleButton("##t", ImVec2(w, h));
    if (clicked) v = !v;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& p = pal();
    float t = anim(ImGui::GetID("t"), v ? 1.0f : 0.0f, 16.0f);
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), mix(p.faint, p.accent, t), h * 0.5f);
    float kx = x + h * 0.5f + (w - h) * t;
    dl->AddCircleFilled(ImVec2(kx, y + h * 0.5f), h * 0.5f - D(3), rgb(0xFFFFFF), 24);
    handCursor();
    ImGui::PopID();
    return clicked;
}

bool checkbox(const char* id, float x, float y, bool& v, const char* label) {
    KeepCursor keep;
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::PushID(id);
    float box = D(18);
    float w = box + D(8) + (label ? textWidth(label, Weight::Regular, sz::body) : 0);
    bool clicked = ImGui::InvisibleButton("##cb", ImVec2(w, box));
    if (clicked) v = !v;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& p = pal();
    float t = anim(ImGui::GetID("t"), v ? 1.0f : 0.0f, 20.0f);
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + box, y + box), mix(p.surface2, p.accent, t), D(5));
    dl->AddRect(ImVec2(x, y), ImVec2(x + box, y + box), mix(p.border, p.accent, t), D(5));
    if (t > 0.05f) icon(dl, Icon::Check, x + box * 0.5f, y + box * 0.5f, 15 * t, p.onAccent);
    if (label) textMid(dl, x + box + D(8), y, y + box, p.text, label);
    handCursor();
    ImGui::PopID();
    return clicked;
}

bool segmented(const char* id, float x, float y, const std::vector<std::string>& labels, const std::vector<Icon>& icons,
               int& sel, float itemWDp, float hDp) {
    KeepCursor keep;
    ImGui::PushID(id);
    const Palette& p = pal();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    size_t n = std::max(labels.size(), icons.size());
    std::vector<float> ws(n);
    float total = 0;
    for (size_t i = 0; i < n; ++i) {
        float w = itemWDp > 0 ? D(itemWDp) : 0;
        if (w == 0) {
            if (i < labels.size() && !labels[i].empty()) w = textWidth(labels[i], Weight::Semi, sz::small) + D(22);
            if (i < icons.size() && icons[i] != Icon::None) w += D(labels.empty() || labels[i].empty() ? 30 : 20);
        }
        ws[i] = w;
        total += w;
    }
    float pad = D(3);
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + total + pad * 2, y + D(hDp)), p.surface2, D(8));
    dl->AddRect(ImVec2(x, y), ImVec2(x + total + pad * 2, y + D(hDp)), p.borderSoft, D(8));
    // Sliding selection pill.
    float selX = x + pad;
    for (int i = 0; i < sel && i < int(n); ++i) selX += ws[i];
    float ax = anim(ImGui::GetID("pos"), selX, 20.0f);
    float aw = anim(ImGui::GetID("w"), sel >= 0 && sel < int(n) ? ws[sel] : 0, 20.0f);
    if (sel >= 0) {
        dl->AddRectFilled(ImVec2(ax, y + pad), ImVec2(ax + aw, y + D(hDp) - pad), p.raised, D(6));
        if (!p.dark) dl->AddRect(ImVec2(ax, y + pad), ImVec2(ax + aw, y + D(hDp) - pad), p.border, D(6));
    }
    bool changed = false;
    float cx = x + pad;
    for (size_t i = 0; i < n; ++i) {
        ImGui::SetCursorScreenPos(ImVec2(cx, y));
        ImGui::PushID(int(i));
        if (ImGui::InvisibleButton("##s", ImVec2(ws[i], D(hDp))) && sel != int(i)) {
            sel = int(i);
            changed = true;
        }
        bool hov = ImGui::IsItemHovered();
        handCursor();
        if (i < labels.size() && !labels[i].empty() && icons.size() > i && icons[i] != Icon::None)
            tooltip(nullptr);
        ImU32 fg = int(i) == sel ? p.text : (hov ? p.text : p.muted);
        float ix = cx + ws[i] * 0.5f;
        bool hasIcon = i < icons.size() && icons[i] != Icon::None;
        bool hasLabel = i < labels.size() && !labels[i].empty();
        if (hasIcon && hasLabel) {
            float lw = textWidth(labels[i], Weight::Semi, sz::small);
            float sx = cx + (ws[i] - lw - D(20)) * 0.5f;
            icon(dl, icons[i], sx + D(8), y + D(hDp) * 0.5f, 16, fg, int(i) == sel);
            textMid(dl, sx + D(20), y, y + D(hDp), fg, labels[i], Weight::Semi, sz::small);
        } else if (hasIcon) {
            icon(dl, icons[i], ix, y + D(hDp) * 0.5f, 18, fg, int(i) == sel);
        } else if (hasLabel) {
            float lw = textWidth(labels[i], Weight::Semi, sz::small);
            textMid(dl, cx + (ws[i] - lw) * 0.5f, y, y + D(hDp), fg, labels[i], Weight::Semi, sz::small);
        }
        ImGui::PopID();
        cx += ws[i];
    }
    ImGui::PopID();
    return changed;
}

// ---- text input ----

namespace {
ImGuiID gFocusReq = 0;
int stringResize(ImGuiInputTextCallbackData* d) {
    if (d->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* s = static_cast<std::string*>(d->UserData);
        s->resize(size_t(d->BufTextLen));
        d->Buf = s->data();
    }
    return 0;
}
struct StemSel {
    int end;
};
int selectStemCb(ImGuiInputTextCallbackData* d) {
    if (d->EventFlag == ImGuiInputTextFlags_CallbackResize) return stringResize(d);
    if (d->EventFlag == ImGuiInputTextFlags_CallbackAlways) {
        auto* st = ImGui::GetStateStorage();
        ImGuiID key = ImGui::GetID("stemdone");
        if (!st->GetBool(key)) {
            std::string s(d->Buf, size_t(d->BufTextLen));
            size_t dot = s.rfind('.');
            int end = (dot == std::string::npos || dot == 0) ? d->BufTextLen : int(dot);
            if (dot != std::string::npos && dot > 4 && s.compare(dot - 4, 4, ".tar") == 0) end = int(dot - 4);
            d->SelectionStart = 0;
            d->SelectionEnd = end;
            d->CursorPos = end;
            st->SetBool(key, true);
        }
    }
    return 0;
}
}  // namespace

void focusInput(const char* id) { gFocusReq = ImGui::GetID(id); }

InputResult textInput(const char* id, float x, float y, float w, std::string& value, const InputOpts& o) {
    KeepCursor keep;
    InputResult r;
    ImGui::PushID(id);
    ImGuiID myId = ImGui::GetID("");
    const Palette& p = pal();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float h = D(o.hDp);
    float lead = o.leading != Icon::None ? D(30) : D(10);
    float trail = (o.clearButton && !value.empty()) ? D(30) : D(8);
    ImGuiID frameId = ImGui::GetID("##in");
    bool active = ImGui::GetActiveID() == frameId;
    float f = anim(ImGui::GetID("f"), active ? 1.0f : 0.0f, 18.0f);
    if (!o.flat) {
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), mix(p.surface2, p.surface, f), D(o.radiusDp));
        dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), mix(p.border, p.accent, f), D(o.radiusDp), 0, D(1) + D(0.5f) * f);
    }
    if (o.leading != Icon::None) icon(dl, o.leading, x + D(16), y + h * 0.5f, 18, mix(p.muted, p.accentText, f));
    // "Appearing" per input, not per window: an inline rename field shows up inside a list that
    // has been open for a while, and must still take the keyboard right away.
    static std::unordered_map<ImGuiID, int> lastSeen;
    int fc = ImGui::GetFrameCount();
    auto seen = lastSeen.find(myId);
    bool appearing = seen == lastSeen.end() || seen->second < fc - 1;
    lastSeen[myId] = fc;
    if (lastSeen.size() > 256) lastSeen.clear();
    if ((o.autofocus && appearing) || gFocusReq == myId) {
        ImGui::SetKeyboardFocusHere();
        gFocusReq = 0;
    }
    ImGui::SetCursorScreenPos(ImVec2(x + lead, y + (h - ImGui::GetFontSize()) * 0.5f - D(1)));
    ImGui::PushItemWidth(w - lead - trail);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, D(1)));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, p.muted);
    ImGuiInputTextFlags fl = ImGuiInputTextFlags_CallbackResize;
    if (o.enterSubmits) fl |= ImGuiInputTextFlags_EnterReturnsTrue;
    if (o.selectAll) fl |= ImGuiInputTextFlags_AutoSelectAll;
    if (o.selectStem) fl |= ImGuiInputTextFlags_CallbackAlways;
    if (o.escapeClears) fl |= ImGuiInputTextFlags_EscapeClearsAll;
    if (value.capacity() < 64) value.reserve(64);
    std::string before = value;
    bool ret = ImGui::InputTextWithHint("##in", o.hint ? o.hint : "", value.data(), value.capacity() + 1, fl,
                                        o.selectStem ? selectStemCb : stringResize, &value);
    value.resize(std::strlen(value.c_str()));
    r.active = ImGui::IsItemActive();
    r.focused = ImGui::IsItemFocused();
    if (ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Escape)) r.cancelled = true;
    if (ret) r.submitted = true;
    r.changed = value != before;
    if (!r.active && o.selectStem) ImGui::GetStateStorage()->SetBool(ImGui::GetID("stemdone"), false);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar();
    ImGui::PopItemWidth();
    if (o.clearButton && !value.empty()) {
        if (iconButton("clr", x + w - D(30), y + (h - D(26)) * 0.5f, Icon::Close, "Clear", false, true, 26, 16)) {
            value.clear();
            r.changed = r.cleared = true;
            gFocusReq = myId;
        }
    }
    ImGui::PopID();
    return r;
}

// ---- menus ----

void openMenu(const char* id) { ImGui::OpenPopup(id); }

bool beginMenu(const char* id, float minW) {
    const Palette& p = pal();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(D(5), D(5)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, D(10));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, D(10));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, D(6));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, p.raised);
    ImGui::PushStyleColor(ImGuiCol_Border, p.border);
    // Never taller than the window: a menu that does not fit scrolls (thin bar) instead of running off-screen.
    float maxH = ImGui::GetIO().DisplaySize.y - D(16);
    ImGui::SetNextWindowSizeConstraints(ImVec2(D(minW), 0), ImVec2(D(420), maxH));
    bool open = ImGui::BeginPopup(id, ImGuiWindowFlags_NoMove);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(6);
    if (open) {
        // Soft shadow behind the popup (drawn into the background list).
        ImVec2 a = ImGui::GetWindowPos(), b = ImVec2(a.x + ImGui::GetWindowWidth(), a.y + ImGui::GetWindowHeight());
        shadow(ImGui::GetBackgroundDrawList(), a.x, a.y, b.x, b.y, 10, 14, 0.4f);
    }
    return open;
}

namespace {
std::vector<MenuRowLog>* gMenuLog = nullptr;
void logRow(const char* label, float y0, float y1, ImGuiWindow* host) {
    if (!gMenuLog) return;
    gMenuLog->push_back({label, y0, y1, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().y, host->DC.CursorPos.y, host->ID});
}
}  // namespace

void setMenuRowLog(std::vector<MenuRowLog>* log) { gMenuLog = log; }

bool menuItem(const char* label, Icon ic, const char* shortcut, bool enabled, bool danger, bool checked, bool keepOpen) {
    const Palette& p = pal();
    float w = std::max(ImGui::GetContentRegionAvail().x, D(200));
    float h = menuRowH();
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::PushID(label);
    if (!enabled) ImGui::BeginDisabled();
    bool clicked = ImGui::InvisibleButton("##mi", ImVec2(w, h), ImGuiButtonFlags_EnableNav);  // arrow keys + Enter
    bool hov = ImGui::IsItemHovered() || (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible);
    logRow(label, pos.y, pos.y + h, ImGui::GetCurrentWindow());
    if (!enabled) ImGui::EndDisabled();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (hov && enabled) dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), danger ? p.dangerSoft : p.hover, D(6));
    ImU32 fg = !enabled ? p.faint : danger ? p.danger : p.text;
    if (checked) icon(dl, Icon::Check, pos.x + D(17), pos.y + h * 0.5f, 18, p.accentText);
    else if (ic != Icon::None) icon(dl, ic, pos.x + D(17), pos.y + h * 0.5f, 18, !enabled ? p.faint : danger ? p.danger : p.text2);
    float sw = shortcut ? textWidth(shortcut, Weight::Regular, sz::small) : 0;
    textMid(dl, pos.x + D(36), pos.y, pos.y + h, fg, label, Weight::Regular, sz::body, w - D(48) - sw);
    if (shortcut) textMid(dl, pos.x + w - D(10) - sw, pos.y, pos.y + h, p.muted, shortcut, Weight::Regular, sz::small);
    if (enabled) handCursor();
    ImGui::PopID();
    if (clicked && enabled && !keepOpen) ImGui::CloseCurrentPopup();
    return clicked && enabled;
}

float menuRowH() { return D(32); }

namespace {
std::vector<bool> gSubInline;  // per open menuSub: drawn inline (phones) or as an ImGui child menu
}

bool menuSub(const char* label, Icon ic) {
    const Palette& p = pal();
    ImGuiStyle& style = ImGui::GetStyle();
    ImVec2 pos = ImGui::GetCursorScreenPos();
    float w = std::max(ImGui::GetContentRegionAvail().x, D(200));
    float h = menuRowH();
    // Phones: no room for a menu beside the menu, so the row expands its items in place (accordion)
    // instead of ImGui's child menu, which would overlap the parent and leave half-covered rows.
    if (ImGui::GetIO().DisplaySize.x < D(700)) {
        ImGui::PushID(label);
        ImGuiID key = ImGui::GetID("##subopen");
        ImGuiStorage* st = ImGui::GetStateStorage();
        if (ImGui::IsWindowAppearing()) st->SetBool(key, false);  // every menu opens folded
        bool open = st->GetBool(key, false);
        bool clicked = ImGui::InvisibleButton("##sub", ImVec2(w, h));
        bool hov = ImGui::IsItemHovered();
        logRow(label, pos.y, pos.y + h, ImGui::GetCurrentWindow());
        ImGui::PopID();
        if (clicked) {
            open = !open;
            st->SetBool(key, open);
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (hov || open) dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), p.hover, D(6));
        if (ic != Icon::None) icon(dl, ic, pos.x + D(17), pos.y + h * 0.5f, 18, p.text2);
        textMid(dl, pos.x + D(36), pos.y, pos.y + h, p.text, label);
        icon(dl, open ? Icon::ExpandLess : Icon::ExpandMore, pos.x + w - D(16), pos.y + h * 0.5f, 18, p.muted);
        handCursor();
        if (open) {
            gSubInline.push_back(true);
            ImGui::Indent(D(14));
        }
        return open;
    }
    // ImGui's BeginMenu row is only one text line tall (a Selectable sized to the label), while our
    // menuItem rows are 32 dp: left alone it squeezed into the row below it. Selectables extend their
    // hit box by half the item spacing above and below, so spacing = row - label makes the hit box and
    // the hover fill exactly one full row; the layout cursor is then put where a menuItem leaves it.
    float labelH = ImGui::CalcTextSize(label).y;
    float spacingY = style.ItemSpacing.y;
    float extra = std::max(0.0f, h - labelH);
    ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y + std::floor(extra * 0.5f)));
    float backupRounding = style.MenuItemRounding;
    style.MenuItemRounding = D(6);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemSpacing.x, extra));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(D(5), D(5)));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, D(10));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, p.raised);
    ImGui::PushStyleColor(ImGuiCol_Border, p.border);
    ImGui::PushStyleColor(ImGuiCol_Header, p.hover);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, p.hover);
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(0, 0, 0, 0));
    bool open = ImGui::BeginMenu(label);
    ImVec2 hitMin = ImGui::GetItemRectMin(), hitMax = ImGui::GetItemRectMax();  // BeginMenu restores the row as last item
    ImGui::PopStyleColor(5);
    ImGui::PopStyleVar(4);
    style.MenuItemRounding = backupRounding;
    ImGuiWindow* host = open ? ImGui::GetCurrentWindow()->ParentWindow : ImGui::GetCurrentWindow();
    if (open) {
        ImVec2 a = ImGui::GetWindowPos(), b(a.x + ImGui::GetWindowWidth(), a.y + ImGui::GetWindowHeight());
        shadow(ImGui::GetBackgroundDrawList(), a.x, a.y, b.x, b.y, 10, 14, 0.4f);
        gSubInline.push_back(false);
    }
    host->DC.CursorPos = ImVec2(pos.x, pos.y + h + spacingY);
    host->DC.CursorPosPrevLine = ImVec2(pos.x + w, pos.y);
    host->DC.CursorMaxPos.y = std::max(host->DC.CursorMaxPos.y, pos.y + h);
    if (gMenuLog) gMenuLog->push_back({label, pos.y, pos.y + h, hitMin.y, hitMax.y, host->DC.CursorPos.y, host->ID});
    ImDrawList* dl = host->DrawList;
    if (ic != Icon::None) icon(dl, ic, pos.x + D(17), pos.y + h * 0.5f, 18, p.text2);
    textMid(dl, pos.x + D(36), pos.y, pos.y + h, p.text, label);
    icon(dl, Icon::ChevronRight, pos.x + w - D(16), pos.y + h * 0.5f, 18, p.muted);
    return open;
}

void menuSubEnd() {
    bool inl = !gSubInline.empty() && gSubInline.back();
    if (!gSubInline.empty()) gSubInline.pop_back();
    if (inl) ImGui::Unindent(D(14));
    else ImGui::EndMenu();
}

void menuHeader(const char* label) {
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(D(10), D(26)));
    text(ImGui::GetWindowDrawList(), pos.x + D(12), pos.y + D(8), pal().muted, label, Weight::Semi, sz::caption);
}

void menuSeparator() {
    ImVec2 pos = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    ImGui::Dummy(ImVec2(w, D(9)));
    hline(ImGui::GetWindowDrawList(), pos.x + D(6), pos.x + w - D(6), pos.y + D(4), pal().borderSoft);
}

void endMenu() {
    ImGui::NavMoveRequestTryWrapping(ImGui::GetCurrentWindow(), ImGuiNavMoveFlags_LoopY);  // Up on the first row goes to the last
    ImGui::EndPopup();
}

// ---- dialogs ----

void openDialog(const char* id) { ImGui::OpenPopup(id); }

bool beginDialog(const char* id, const char* title, float wDp, bool* open, Icon ic) {
    const Palette& p = pal();
    ImGuiIO& io = ImGui::GetIO();
    float w = std::min(D(wDp), io.DisplaySize.x - D(24));
    ImGui::SetNextWindowSize(ImVec2(w, 0), ImGuiCond_Always);
    ImGui::SetNextWindowSizeConstraints(ImVec2(w, 0), ImVec2(w, io.DisplaySize.y - D(32)));
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));  // centred: a full-height dialog must not run off the top
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(D(20), D(18)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, D(14));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(D(8), D(8)));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, p.raised);
    ImGui::PushStyleColor(ImGuiCol_Border, p.border);
    bool shown = ImGui::BeginPopupModal(id, nullptr,
                                        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(4);
    if (!shown) {
        if (open) *open = false;
        return false;
    }
    ImVec2 a = ImGui::GetWindowPos();
    float ww = ImGui::GetWindowWidth(), wh = ImGui::GetWindowHeight();
    shadow(ImGui::GetBackgroundDrawList(), a.x, a.y, a.x + ww, a.y + wh, 14, 24, 0.5f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 c = ImGui::GetCursorScreenPos();
    float tx = c.x;
    if (ic != Icon::None) {
        dl->AddRectFilled(ImVec2(c.x, c.y), ImVec2(c.x + D(30), c.y + D(30)), p.accentSoft, D(8));
        icon(dl, ic, c.x + D(15), c.y + D(15), 18, p.accentText);
        tx += D(40);
    }
    textMid(dl, tx, c.y, c.y + D(30), p.text, title, Weight::Semi, sz::title, ww - D(100));
    if (iconButton("dlgclose", a.x + ww - D(20) - D(30), c.y, Icon::Close, "Close", false, true, 30, 18) ||
        (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::GetIO().WantTextInput)) {
        ImGui::CloseCurrentPopup();
        if (open) *open = false;
    }
    ImGui::SetCursorScreenPos(ImVec2(c.x, c.y + D(44)));
    return true;
}

void endDialog() { ImGui::EndPopup(); }
void closeCurrentDialog() { ImGui::CloseCurrentPopup(); }

void progressBar(ImDrawList* dl, float x0, float y0, float x1, float h, float frac, bool indeterminate) {
    const Palette& p = pal();
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + h), p.surface2, h * 0.5f);
    if (indeterminate) {
        float t = float(std::fmod(nowSec() * 0.9, 1.0));
        float w = (x1 - x0) * 0.3f;
        float s = x0 + (x1 - x0 + w) * easeOutCubic(t) - w;
        dl->PushClipRect(ImVec2(x0, y0), ImVec2(x1, y0 + h), true);
        dl->AddRectFilled(ImVec2(s, y0), ImVec2(s + w, y0 + h), p.accent, h * 0.5f);
        dl->PopClipRect();
        keepAnimating();
        return;
    }
    frac = std::clamp(frac, 0.0f, 1.0f);
    if (frac > 0) dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + std::max(h, (x1 - x0) * frac), y0 + h), p.accent, h * 0.5f);
}

void spinner(ImDrawList* dl, float cx, float cy, float r, ImU32 c) {
    float t = float(nowSec() * 5.0);
    dl->PathArcTo(ImVec2(cx, cy), r, t, t + 4.2f, 24);
    dl->PathStroke(c, 0, std::max(1.5f, r * 0.22f));
    keepAnimating();
}

void badge(ImDrawList* dl, float x, float y, const std::string& s, ImU32 bg, ImU32 fg) {
    float w = textWidth(s, Weight::Semi, sz::caption) + D(12);
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + D(18)), bg, D(9));
    textMid(dl, x + D(6), y, y + D(18), fg, s, Weight::Semi, sz::caption);
}

}  // namespace ui
