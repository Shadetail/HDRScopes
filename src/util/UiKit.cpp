#include "util/UiKit.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

bool UiResetClicked() {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride) || !ImGui::IsMouseClicked(ImGuiMouseButton_Right))
        return false;
    // A numeric editor would otherwise copy its old text back over the reset.
    if (ImGui::IsItemActive()) ImGui::ClearActiveID();
    return true;
}

namespace ui {
namespace {

// The shared settings grid: where the control column starts and how wide it is.
struct RowGeom { float ctrlX, ctrlW; };
RowGeom CalcRow() {
    const ImGuiWindow* w = ImGui::GetCurrentWindow();
    const float left = w->WorkRect.Min.x, right = w->WorkRect.Max.x;
    const float ctrlX = left + floorf((right - left) * 0.43f);
    return { ctrlX, right - ctrlX };
}

// Labels may carry an "##id" suffix that is not displayed.
const char* LabelEnd(const char* label) { return ImGui::FindRenderedTextEnd(label); }

const float kSwitchW = 30.0f, kSwitchH = 17.0f;  // 1x px

// Eased 0..1 position of a switch, stored per item.
float SwitchAnim(ImGuiID id, bool on) {
    float* t = ImGui::GetStateStorage()->GetFloatRef(id, on ? 1.0f : 0.0f);
    const float target = on ? 1.0f : 0.0f;
    *t += (target - *t) * std::min(1.0f, ImGui::GetIO().DeltaTime * 16.0f);
    if (fabsf(target - *t) < 0.01f) *t = target;
    return *t;
}

void DrawSwitch(ImDrawList* dl, ImVec2 p, float t, bool hovered) {
    const float u = UiScale();
    const float w = kSwitchW * u, h = kSwitchH * u, r = h * 0.5f;
    const ImVec4 track = ImLerp(C(hovered ? 0x454545 : 0x373737), C(col::Accent), t);
    const ImVec4 knob  = ImLerp(C(0xd0d0d0), C(col::OnAccent), t);
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(track), r);
    dl->AddCircleFilled(ImVec2(p.x + r + (w - h) * t, p.y + r), r - 2.5f * u, ImGui::GetColorU32(knob));
}

// SliderScalar's behavior (ImGui 1.90.6) with our own look: a thin track with
// a round thumb, and the value as text in a column to its right. Clicking the
// value, or ctrl-clicking anywhere, turns the row into a text field.
bool SliderImpl(const char* strId, ImGuiDataType type, void* v, const void* lo, const void* hi,
                const char* fmt, ImGuiSliderFlags flags, const char* display, float valueW) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    ImGuiContext& g = *GImGui;
    const ImGuiStyle& style = g.Style;
    const ImGuiID id = window->GetID(strId);
    const float u = UiScale();
    if (valueW <= 0.0f) valueW = 58.0f * u;  // one width everywhere, so every track is the same length
    const float gap = 10.0f * u;

    const ImRect bb(window->DC.CursorPos,
                    ImVec2(window->DC.CursorPos.x + ImGui::CalcItemWidth(), window->DC.CursorPos.y + ImGui::GetFrameHeight()));
    ImGui::ItemSize(bb, style.FramePadding.y);
    if (!ImGui::ItemAdd(bb, id, &bb, ImGuiItemFlags_Inputable)) return false;
    if (!fmt) fmt = ImGui::DataTypeGetInfo(type)->PrintFmt;

    const ImRect track(bb.Min.x, bb.Min.y, std::max(bb.Min.x + 20.0f * u, bb.Max.x - valueW - gap), bb.Max.y);
    const bool hovered = ImGui::ItemHoverable(bb, id, g.LastItemData.InFlags);
    const bool overValue = hovered && g.IO.MousePos.x > track.Max.x + gap * 0.4f;
    bool textInput = ImGui::TempInputIsActive(id);
    if (!textInput) {
        const bool clicked = hovered && ImGui::IsMouseClicked(0, id);
        const bool makeActive = clicked || g.NavActivateId == id;
        if (makeActive && clicked) ImGui::SetKeyOwner(ImGuiKey_MouseLeft, id);
        if (makeActive)
            if ((clicked && (g.IO.KeyCtrl || overValue)) ||
                (g.NavActivateId == id && (g.NavActivateFlags & ImGuiActivateFlags_PreferInput)))
                textInput = true;
        if (makeActive && !textInput) {
            ImGui::SetActiveID(id, window);
            ImGui::SetFocusID(id, window);
            ImGui::FocusWindow(window);
            g.ActiveIdUsingNavDirMask |= (1 << ImGuiDir_Left) | (1 << ImGuiDir_Right);
        }
    }
    if (textInput) {
        const bool clampInput = (flags & ImGuiSliderFlags_AlwaysClamp) != 0;
        return ImGui::TempInputScalar(bb, id, strId, type, v, fmt, clampInput ? lo : nullptr, clampInput ? hi : nullptr);
    }

    ImGui::RenderNavHighlight(bb, id);
    ImRect grab;
    ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, 12.0f * u);
    const bool changed = ImGui::SliderBehavior(track, id, type, v, lo, hi, fmt, flags, &grab);
    ImGui::PopStyleVar();
    if (changed) ImGui::MarkItemEdited(id);

    ImDrawList* dl = window->DrawList;
    const bool active = g.ActiveId == id;
    const float cy = floorf((bb.Min.y + bb.Max.y) * 0.5f);
    const float gx = grab.Max.x > grab.Min.x ? (grab.Min.x + grab.Max.x) * 0.5f : track.Min.x;
    const float th = 2.0f * u;
    // The drawn track spans the thumb's travel (SliderBehavior keeps the grab
    // inside the frame), so nothing pokes out past the thumb at either end.
    const float tx0 = track.Min.x + 2.0f + 6.0f * u, tx1 = track.Max.x - 2.0f - 6.0f * u;
    dl->AddRectFilled(ImVec2(tx0 - th, cy - th), ImVec2(tx1 + th, cy + th), U(0x373737), th);
    if (gx > tx0 + 0.5f)
        dl->AddRectFilled(ImVec2(tx0 - th, cy - th), ImVec2(gx, cy + th), U(active || hovered ? 0xffffff : 0xd4d4d4), th);
    dl->AddCircleFilled(ImVec2(gx, cy), 6.5f * u, U(col::Panel));
    dl->AddCircleFilled(ImVec2(gx, cy), 5.0f * u, U(active || hovered ? 0xffffff : 0xe6e6e6));

    char buf[64];
    const char* txt = display;
    if (!txt) { ImGui::DataTypeFormatString(buf, IM_ARRAYSIZE(buf), type, v, fmt); txt = buf; }
    const ImVec2 ts = ImGui::CalcTextSize(txt);
    dl->AddText(ImVec2(bb.Max.x - ts.x, bb.Min.y + style.FramePadding.y), U(overValue ? col::Text : col::TextDim), txt);
    return changed;
}

} // namespace

// ---- settings rows -----------------------------------------------------------
void Section(const char* title) {
    const float u = UiScale();
    const ImGuiWindow* w = ImGui::GetCurrentWindow();
    // Every section but the first opens with space and a hairline rule.
    if (w->DC.CursorPos.y > w->DC.CursorStartPos.y + 1.0f) {
        ImGui::Dummy(ImVec2(0, 9.0f * u));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(w->WorkRect.Min.x, p.y), ImVec2(w->WorkRect.Max.x, p.y), U(col::Line));
        ImGui::Dummy(ImVec2(0, 9.0f * u));
    }
    char up[64];
    size_t i = 0;
    for (; title[i] && i + 1 < sizeof(up); ++i) up[i] = (char)toupper((unsigned char)title[i]);
    up[i] = '\0';
    ImGui::PushFont(Font(UiFont::SmallBold));
    ImGui::PushStyleColor(ImGuiCol_Text, C(col::TextDim));
    ImGui::TextUnformatted(up);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 1.0f * u));
}

void Hint(const char* text) {
    ImGui::PushFont(Font(UiFont::Small));
    ImGui::PushStyleColor(ImGuiCol_Text, C(col::TextFaint));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

namespace { ImVector<ImVec2> g_subStart; }

void BeginSub() {
    g_subStart.push_back(ImGui::GetCursorScreenPos());
    ImGui::Indent(18.0f * UiScale());
}

void EndSub() {
    const float u = UiScale();
    ImGui::Unindent(18.0f * u);
    const ImVec2 a = g_subStart.back();
    g_subStart.pop_back();
    const float x = floorf(a.x + 5.0f * u) + 0.5f;
    const float y1 = ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y - 3.0f * u;
    if (y1 > a.y) ImGui::GetWindowDrawList()->AddLine(ImVec2(x, a.y + 3.0f * u), ImVec2(x, y1), U(col::Border));
    ImGui::Dummy(ImVec2(0.0f, 2.0f * u));
}

void BeginRow(const char* label) {
    const RowGeom g = CalcRow();
    ImGui::BeginGroup();
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, C(col::TextDim));
    ImGui::TextUnformatted(label, LabelEnd(label));
    ImGui::PopStyleColor();
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorScreenPos(ImVec2(g.ctrlX, ImGui::GetCursorScreenPos().y));
    ImGui::SetNextItemWidth(g.ctrlW);
}

void EndRow() {
    ImGui::EndGroup();
    // EndGroup forwards active children, but a keyboard-focused slider or
    // combo is usually inactive. Let its row's delayed tooltip see the focus.
    ImGuiContext& g = *GImGui;
    ImGuiWindow* w = g.CurrentWindow;
    if (g.NavDisableMouseHover && g.NavId && g.NavWindow == w && !g.LastItemData.ID &&
        g.LastItemData.Rect.Contains(ImGui::WindowRectRelToAbs(w, w->NavRectRel[g.NavLayer])))
        g.LastItemData.ID = g.NavId;
}

void AlignRowRight(float contentW) {
    const ImGuiWindow* w = ImGui::GetCurrentWindow();
    ImGui::SetCursorScreenPos(ImVec2(w->WorkRect.Max.x - contentW, ImGui::GetCursorScreenPos().y));
}

float ChipWidth(const char* label) {
    return ImGui::CalcTextSize(label, LabelEnd(label)).x + 16.0f * UiScale();
}

bool ToggleRow(const char* label, bool* v) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    const ImGuiStyle& style = ImGui::GetStyle();
    const float u = UiScale();
    const ImGuiID id = window->GetID(label);
    const ImVec2 pos = window->DC.CursorPos;
    const ImRect bb(pos, ImVec2(window->WorkRect.Max.x, pos.y + ImGui::GetFrameHeight()));
    ImGui::ItemSize(bb, style.FramePadding.y);
    if (!ImGui::ItemAdd(bb, id)) return false;
    bool hovered, held;
    const bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held);
    if (pressed) { *v = !*v; ImGui::MarkItemEdited(id); }
    ImGui::RenderNavHighlight(bb, id);
    ImDrawList* dl = window->DrawList;
    dl->AddText(ImVec2(pos.x, pos.y + style.FramePadding.y), U(hovered ? col::Text : col::TextDim), label, LabelEnd(label));
    DrawSwitch(dl, ImVec2(bb.Max.x - kSwitchW * u, floorf((bb.Min.y + bb.Max.y - kSwitchH * u) * 0.5f)),
               SwitchAnim(id, *v), hovered);
    return pressed;
}

bool SliderRow(const char* label, float* v, float lo, float hi, const char* fmt,
               ImGuiSliderFlags flags, const char* display, float valueW) {
    BeginRow(label);
    ImGui::PushID(label);
    const bool changed = SliderImpl("##v", ImGuiDataType_Float, v, &lo, &hi, fmt, flags, display, valueW);
    ImGui::PopID();
    EndRow();
    return changed;
}

bool SliderIntRow(const char* label, int* v, int lo, int hi, const char* fmt, const char* display, float valueW) {
    BeginRow(label);
    ImGui::PushID(label);
    const bool changed = SliderImpl("##v", ImGuiDataType_S32, v, &lo, &hi, fmt, 0, display, valueW);
    ImGui::PopID();
    EndRow();
    return changed;
}

bool PercentRow(const char* label, float* v01) {
    float pct = *v01 * 100.0f;
    if (!SliderRow(label, &pct, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) return false;
    if (!(pct >= 0.0f && pct <= 100.0f)) return false;  // rejects NaN from text entry
    *v01 = pct / 100.0f;
    return true;
}

bool GainRow(const char* label, float* gain, float lo, float hi) {
    const float llo = log10f(lo), lhi = log10f(hi);
    float t = (log10f(std::clamp(*gain, lo, hi)) - llo) / (lhi - llo) * 100.0f;
    char disp[16];
    snprintf(disp, sizeof(disp), "%.0f", t);
    // One decimal of travel keeps the steps fine across a wide log range; the
    // row shows the rounded figure.
    if (!SliderRow(label, &t, 0.0f, 100.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp, disp)) return false;
    if (!(t >= 0.0f && t <= 100.0f)) return false;  // rejects NaN from text entry
    *gain = powf(10.0f, llo + t / 100.0f * (lhi - llo));
    return true;
}

bool SegmentedRow(const char* label, int* v, const char* const* items, int n, const char* const* tips) {
    BeginRow(label);
    const bool changed = Segmented(label, v, items, n, tips);
    EndRow();
    return changed;
}

bool ComboRow(const char* label, int* v, const char* const* items, int n) {
    bool changed = false;
    BeginRow(label);
    ImGui::PushID(label);
    const int cur = std::clamp(*v, 0, n - 1);
    if (BeginCombo("##v", items[cur])) {
        for (int i = 0; i < n; ++i)
            if (ComboItem(items[i], i == cur) && i != *v) { *v = i; changed = true; }
        EndCombo();
    }
    ImGui::PopID();
    EndRow();
    return changed;
}

// ---- standalone widgets ------------------------------------------------------
bool HitButton(const char* id, ImVec2 size) {
    const bool pressed = ImGui::InvisibleButton(id, size);
    if (ImGui::IsItemVisible())
        ImGui::RenderNavHighlight(GImGui->LastItemData.Rect, ImGui::GetItemID());
    return pressed;
}

bool Toggle(const char* id, bool* v) {
    const float u = UiScale();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 size(kSwitchW * u, ImGui::GetFrameHeight());
    const bool pressed = HitButton(id, size);
    if (pressed) *v = !*v;
    DrawSwitch(ImGui::GetWindowDrawList(), ImVec2(p.x, floorf(p.y + (size.y - kSwitchH * u) * 0.5f)),
               SwitchAnim(ImGui::GetItemID(), *v), ImGui::IsItemHovered());
    return pressed;
}

bool Segmented(const char* id, int* v, const char* const* items, int n, const char* const* tips) {
    const float u = UiScale();
    // InvisibleButton requires a nonzero hit box even in a clipped sidebar.
    const float w = std::max((float)n, ImGui::CalcItemWidth()), h = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float r = ImGui::GetStyle().FrameRounding;
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), U(col::Raised), r);
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), U(col::Border), r);

    // Equal segments when every label fits one. Otherwise each segment takes
    // its label's width plus an equal share of the spare room, so a long label
    // ("LRGB rows") borrows from its short neighbors instead of being cut.
    // Measured in the selected weight, the wider one, so the split doesn't
    // move with the selection.
    ImFont* onFont = Font(UiFont::Bold);
    auto labelW = [&](int i) { return onFont->CalcTextSizeA(onFont->FontSize, FLT_MAX, 0.0f, items[i]).x; };
    float sumW = 0.0f, maxW = 0.0f;
    for (int i = 0; i < n; ++i) { const float tw = labelW(i); sumW += tw; maxW = std::max(maxW, tw); }
    const float segW = w / (float)n, inset = 2.0f * u;
    const bool equal = maxW + 2.0f * (inset + 5.0f * u) <= segW;
    const float spare = (w - sumW) / (float)n;

    bool changed = false;
    ImGui::BeginGroup();
    ImGui::PushID(id);
    float edge = p.x;
    float left = floorf(p.x);
    const float right = floorf(p.x + w);
    for (int i = 0; i < n; ++i) {
        float next = right;
        if (i + 1 < n) {
            if (equal)             edge = p.x + segW * (i + 1);
            else if (spare > 0.0f) edge += labelW(i) + spare;
            else                   edge += w * labelW(i) / sumW;
            // Reserve a distinct pixel for this item and each remaining item.
            next = std::clamp(floorf(edge), left + 1.0f, right - (n - i - 1));
        }
        const ImVec2 a(left, p.y), b(next, p.y + h);
        left = next;
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(i);
        if (HitButton("##seg", ImVec2(b.x - a.x, h)) && *v != i) { *v = i; changed = true; }
        const bool hov = ImGui::IsItemHovered();
        if (tips && tips[i]) UiTip(tips[i], p, ImVec2(p.x + w, p.y + h));  // quiet as one control
        ImGui::PopID();
        if (b.x - a.x <= 2.0f * inset) continue;
        const bool on = *v == i;
        // The chosen segment takes the accent fill, like a switch that is on
        // (dark text on it gets the heavier weight: see ui::Button).
        if (on)
            dl->AddRectFilled(ImVec2(a.x + inset, a.y + inset), ImVec2(b.x - inset, b.y - inset), U(col::Accent), r - inset);
        else if (hov)
            dl->AddRectFilled(ImVec2(a.x + inset, a.y + inset), ImVec2(b.x - inset, b.y - inset), U(col::ControlHov), r - inset);
        ImFont* font = Font(on ? UiFont::Bold : UiFont::Body);
        const ImVec2 ts = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, items[i]);
        const ImVec4 clip(a.x + inset, a.y, b.x - inset, b.y);
        dl->AddText(font, font->FontSize, ImVec2(floorf((a.x + b.x - ts.x) * 0.5f), a.y + ImGui::GetStyle().FramePadding.y),
                    U(on ? col::OnAccent : hov ? col::Text : col::TextDim), items[i], nullptr, 0.0f, &clip);
    }
    ImGui::PopID();
    ImGui::EndGroup();
    return changed;
}

bool BeginCombo(const char* id, const char* preview) {
    const float u = UiScale();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::CalcItemWidth(), h = ImGui::GetFrameHeight();
    // The popup takes its padding at Begin; item spacing must only change once
    // inside it (the combo's own row still advances with the normal spacing).
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(5.0f * u, 5.0f * u));
    const bool open = ImGui::BeginCombo(id, preview, ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_HeightLarge);
    ImGui::PopStyleVar();
    DrawIcon(dl, Icon::Chevron, ImVec2(p.x + w - 14.0f * u, p.y + h * 0.5f), 8.0f * u, U(col::TextFaint));
    if (open) ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 2.0f * u));
    return open;
}

void EndCombo() {
    ImGui::PopStyleVar();
    ImGui::EndCombo();
}

bool ComboItem(const char* label, bool selected) {
    const float u = UiScale();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const char* end = LabelEnd(label);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetTextLineHeight() + 9.0f * u;
    const float w = std::max(ImGui::GetContentRegionAvail().x, ImGui::CalcTextSize(label, end).x + 44.0f * u);
    ImGui::PushID(label);
    ImGui::PushStyleColor(ImGuiCol_Header, 0u);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, 0u);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, 0u);
    const bool pressed = ImGui::Selectable("##item", false, 0, ImVec2(w, h));
    ImGui::PopStyleColor(3);
    ImGui::PopID();
    // Highlight = pointed at (mouse, or keyboard focus while keyboard nav is
    // showing); the current choice is marked by its check, not by a fill.
    const bool hot = ImGui::IsItemHovered() || (ImGui::IsItemFocused() && !GImGui->NavDisableHighlight);
    if (hot) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), U(col::ControlHov), 5.0f * u);
    if (selected) DrawIcon(dl, Icon::Check, ImVec2(p.x + 13.0f * u, p.y + h * 0.5f), 9.0f * u, U(col::Text));
    dl->AddText(ImVec2(p.x + 27.0f * u, p.y + 4.5f * u), U(selected || hot ? col::Text : col::TextDim), label, end);
    if (selected) ImGui::SetItemDefaultFocus();
    return pressed;
}

bool Chip(const char* label, bool on, ImU32 onColor) {
    const float u = UiScale();
    const char* end = LabelEnd(label);
    const ImVec2 ts = ImGui::CalcTextSize(label, end);
    const ImVec2 size(ts.x + 16.0f * u, ImGui::GetFrameHeight());
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = HitButton(label, size);
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 q(p.x + size.x, p.y + size.y);
    const float r = ImGui::GetStyle().FrameRounding;
    ImU32 text = U(hov ? col::TextDim : col::TextFaint), border = U(col::Border);
    if (on) {
        text = U(col::Text);
        if (onColor) {
            dl->AddRectFilled(p, q, (onColor & 0x00FFFFFFu) | 0x30000000u, r);
            border = (onColor & 0x00FFFFFFu) | 0xC0000000u;
        } else {
            dl->AddRectFilled(p, q, U(0x373737), r);
            border = U(col::BorderHi);
        }
    } else if (hov) {
        dl->AddRectFilled(p, q, U(col::Control), r);
    }
    dl->AddRect(p, q, border, r);
    dl->AddText(ImVec2(p.x + 8.0f * u, p.y + ImGui::GetStyle().FramePadding.y), text, label, end);
    return pressed;
}

bool Button(const char* label, const ImVec2& size, bool primary) {
    if (!primary) return ImGui::Button(label, size);
    ImGui::PushStyleColor(ImGuiCol_Button, C(col::Accent));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, C(0xffffff));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, C(0xd4d4d4));
    ImGui::PushStyleColor(ImGuiCol_Text, C(col::OnAccent));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    // Dark text on a light fill renders thin (blending is linear-light), so
    // it gets the heavier weight.
    ImGui::PushFont(Font(UiFont::Bold));
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopFont();
    ImGui::PopStyleColor(5);
    return pressed;
}

bool DangerButton(const char* label, const ImVec2& size) {
    ImGui::PushStyleColor(ImGuiCol_Text, C(0xf08a80));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, C(0x2a1614));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, C(0x3a1c18));
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return pressed;
}

bool DragField(const char* id, float* v, float speed, float lo, float hi, const char* fmt, ImGuiSliderFlags flags, const char* displayFmt) {
    const ImGuiID itemId = ImGui::GetID(id);
    const bool editing = ImGui::TempInputIsActive(itemId);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    // DragFloat centers its value; hide that and draw it left-aligned instead
    // (while typing, the text field shows the value itself).
    if (!editing) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0, 0, 0, 0));
    const bool changed = ImGui::DragFloat(id, v, speed, lo, hi, fmt, flags);
    if (!editing) {
        ImGui::PopStyleColor();
        char buf[64];
        snprintf(buf, sizeof(buf), displayFmt ? displayFmt : fmt, *v);
        const ImGuiStyle& st = ImGui::GetStyle();
        ImGui::GetWindowDrawList()->AddText(ImVec2(p.x + st.FramePadding.x, p.y + st.FramePadding.y), U(col::Text), buf);
    }
    return changed;
}

bool PanelMap(const char* id, int* v, int count, bool stacked) {
    const float u = UiScale();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 size(92.0f * u, 60.0f * u);
    const float gap = 4.0f * u;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = Font(UiFont::Bold);
    bool changed = false;
    ImGui::BeginGroup();
    ImGui::PushID(id);
    for (int i = 0; i < count; ++i) {
        // Same cell order as the scope area: row-major, or column-major when
        // stacked (the 2-up then splits top/bottom).
        int cx = 0, cy = 0, nx = 1, ny = 1;
        if (count == 2) { if (stacked) { ny = 2; cy = i; } else { nx = 2; cx = i; } }
        else if (count == 4) { nx = ny = 2; if (stacked) { cx = i / 2; cy = i % 2; } else { cx = i % 2; cy = i / 2; } }
        const float cw = (size.x - gap * (nx - 1)) / nx, ch = (size.y - gap * (ny - 1)) / ny;
        const ImVec2 a(floorf(p.x + (cw + gap) * cx), floorf(p.y + (ch + gap) * cy)), b(floorf(a.x + cw), floorf(a.y + ch));
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(i);
        if (HitButton("##cell", ImVec2(b.x - a.x, b.y - a.y)) && *v != i) { *v = i; changed = true; }
        const bool hov = ImGui::IsItemHovered();
        ImGui::PopID();
        const bool on = *v == i;
        dl->AddRectFilled(a, b, U(on ? col::Accent : hov ? col::ControlAct : col::Control), 4.0f * u);
        if (!on) dl->AddRect(a, b, U(hov ? col::BorderHi : col::Border), 4.0f * u);
        char num[4]; snprintf(num, sizeof(num), "%d", i + 1);
        const ImVec2 ts = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, num);
        dl->AddText(font, font->FontSize, ImVec2(floorf((a.x + b.x - ts.x) * 0.5f), floorf((a.y + b.y - ts.y) * 0.5f)),
                    U(on ? col::OnAccent : col::TextDim), num);
    }
    ImGui::PopID();
    // Leave the cursor below the map whatever the cell order was.
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(size);
    ImGui::EndGroup();
    return changed;
}

bool Tabs(const char* id, int* v, const char* const* items, int n) {
    const float u = UiScale();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetTextLineHeight() + 15.0f * u;
    const float gap = 20.0f * u;
    bool changed = false;
    float x = p0.x;
    ImGui::BeginGroup();
    ImGui::PushID(id);
    for (int i = 0; i < n; ++i) {
        const ImVec2 ts = ImGui::CalcTextSize(items[i]);
        ImGui::SetCursorScreenPos(ImVec2(x - gap * 0.5f, p0.y));
        ImGui::PushID(i);
        if (HitButton("##tab", ImVec2(ts.x + gap, h)) && *v != i) { *v = i; changed = true; }
        const bool hov = ImGui::IsItemHovered();
        ImGui::PopID();
        const bool on = *v == i;
        dl->AddText(ImVec2(x, p0.y + 6.0f * u), U(on || hov ? col::Text : col::TextDim), items[i]);
        if (on) dl->AddRectFilled(ImVec2(x, p0.y + h - 2.0f * u), ImVec2(x + ts.x, p0.y + h), U(col::Accent), 1.0f * u);
        x += ts.x + gap;
    }
    ImGui::PopID();
    ImGui::EndGroup();
    return changed;
}

// ---- floating chrome ---------------------------------------------------------
void Plate(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float alpha) {
    dl->AddRectFilled(a, b, U(col::Panel, alpha), rounding);
    dl->AddRect(a, b, U(col::Border, alpha), rounding);
}

bool BeginMenu(const char* id, ImVec2 pos) {
    const float u = UiScale();
    ImGui::SetNextWindowPos(pos);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(5.0f * u, 5.0f * u));
    const bool open = ImGui::BeginPopup(id, ImGuiWindowFlags_NoMove);
    ImGui::PopStyleVar();
    if (open) ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 2.0f * u));
    return open;
}

void EndMenu() {
    ImGui::PopStyleVar();
    ImGui::EndPopup();
}

void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 c, float s, ImU32 col) {
    const float u = UiScale();
    const float t = 1.4f * u, hw = s * 0.5f, hh = s * 0.42f;
    c = ImVec2(floorf(c.x) + 0.5f, floorf(c.y) + 0.5f);
    switch (icon) {
    case Icon::Single: case Icon::Split: case Icon::SplitStacked: case Icon::Quad:
        dl->AddRect(ImVec2(c.x - hw, c.y - hh), ImVec2(c.x + hw, c.y + hh), col, 2.0f * u, 0, t);
        if (icon == Icon::Split || icon == Icon::Quad) dl->AddLine(ImVec2(c.x, c.y - hh), ImVec2(c.x, c.y + hh), col, t);
        if (icon == Icon::SplitStacked || icon == Icon::Quad) dl->AddLine(ImVec2(c.x - hw, c.y), ImVec2(c.x + hw, c.y), col, t);
        break;
    case Icon::Sliders: {
        const float ys[3] = { -0.34f, 0.0f, 0.34f }, ks[3] = { 0.18f, -0.2f, 0.06f };
        for (int i = 0; i < 3; ++i) {
            const float y = c.y + ys[i] * s;
            dl->AddLine(ImVec2(c.x - hw, y), ImVec2(c.x + hw, y), col, t);
            dl->AddCircleFilled(ImVec2(c.x + ks[i] * s, y), s * 0.15f, col);
        }
        break;
    }
    case Icon::Gear: {
        dl->AddCircle(c, s * 0.30f, col, 0, t * 1.15f);
        for (int i = 0; i < 8; ++i) {
            const float a = (float)i * 0.78539816f;
            const ImVec2 d(cosf(a), sinf(a));
            dl->AddLine(ImVec2(c.x + d.x * s * 0.36f, c.y + d.y * s * 0.36f), ImVec2(c.x + d.x * s * 0.54f, c.y + d.y * s * 0.54f), col, t * 1.5f);
        }
        break;
    }
    case Icon::Chevron: {
        const ImVec2 pts[3] = { { c.x - hw, c.y - s * 0.22f }, { c.x, c.y + s * 0.28f }, { c.x + hw, c.y - s * 0.22f } };
        dl->AddPolyline(pts, 3, col, 0, t);
        break;
    }
    case Icon::Close:
        dl->AddLine(ImVec2(c.x - hw, c.y - hw), ImVec2(c.x + hw, c.y + hw), col, t);
        dl->AddLine(ImVec2(c.x - hw, c.y + hw), ImVec2(c.x + hw, c.y - hw), col, t);
        break;
    case Icon::Check: {
        const ImVec2 pts[3] = { { c.x - hw, c.y }, { c.x - s * 0.14f, c.y + s * 0.34f }, { c.x + hw, c.y - s * 0.36f } };
        dl->AddPolyline(pts, 3, col, 0, t);
        break;
    }
    case Icon::Plus:
        dl->AddLine(ImVec2(c.x - hw, c.y), ImVec2(c.x + hw, c.y), col, t);
        dl->AddLine(ImVec2(c.x, c.y - hw), ImVec2(c.x, c.y + hw), col, t);
        break;
    case Icon::Zoom: {
        const ImVec2 lens(c.x - s * 0.08f, c.y - s * 0.08f);
        dl->AddCircle(lens, s * 0.34f, col, 0, t);
        dl->AddLine(ImVec2(lens.x + s * 0.25f, lens.y + s * 0.25f), ImVec2(c.x + hw, c.y + hw), col, t * 1.2f);
        break;
    }
    }
}

bool ToolButton(const char* id, Icon icon, bool hasIcon, const char* text, bool active, ImVec2 size, unsigned textCol) {
    const float u = UiScale();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = HitButton(id, size);
    const bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (active) {
        dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), U(0x454545), 5.0f * u);
        dl->AddRect(p, ImVec2(p.x + size.x, p.y + size.y), U(0x6e6e6e), 5.0f * u);
    } else if (hov) {
        dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), U(held ? 0x373737 : col::ControlHov), 5.0f * u);
    }
    const ImU32 c = U(active || hov ? col::Text : textCol);
    const float iconW = 14.0f * u, gap = 7.0f * u;
    const float textW = text ? ImGui::CalcTextSize(text).x : 0.0f;
    float x = p.x + (size.x - ((hasIcon ? iconW : 0.0f) + (hasIcon && text ? gap : 0.0f) + textW)) * 0.5f;
    if (hasIcon) {
        DrawIcon(dl, icon, ImVec2(x + iconW * 0.5f, p.y + size.y * 0.5f), 13.0f * u, c);
        x += iconW + gap;
    }
    if (text) dl->AddText(ImVec2(floorf(x), floorf(p.y + (size.y - ImGui::GetFontSize()) * 0.5f)), c, text);
    return pressed;
}

} // namespace ui
