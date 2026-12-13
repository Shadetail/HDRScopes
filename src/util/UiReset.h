// Reset-to-default gesture for individual controls: right-clicking a control
// resets it to its default. Call right after the widget.
//
// Defaults come from a default-constructed Settings, so they always match the
// initializers in Settings.h.
#pragma once

#include "util/Settings.h"
#include "util/UiTheme.h"
#include "imgui.h"
#include <algorithm>

inline const Settings& UiDefaults() { static const Settings d; return d; }

// Current UI scale (window DPI / 96). Fixed pixel sizes in UI code multiply by
// this; fonts and style paddings are rebuilt in main.cpp's ApplyUiScale.
inline float& UiScale() { static float s = 1.0f; return s; }

// True when the previous item was just right-clicked. Ends an in-progress text
// edit on it, which would otherwise write its old text back over the reset
// (defined in UiKit.cpp).
bool UiResetClicked();

// Applies to the previous item (slider, switch, combo, segmented control...).
template <typename T>
inline bool UiReset(T& v, const T& def) {
    if (UiResetClicked()) { v = def; return true; }
    return false;
}

// The row UiResetRow last ran for (its top-left corner) and whether its value
// was off the default: lets a UiTip that follows on the same row say so.
struct UiResetMark { ImVec2 rowMin{}; int frame = -1; bool modified = false; };
inline UiResetMark& UiLastResetRow() { static UiResetMark m; return m; }

// UiReset for a settings row: additionally marks the row with a small dot in
// the left gutter while its value differs from the default, which is what
// makes the right-click reset discoverable.
template <typename T>
inline bool UiResetRow(T& v, const T& def) {
    const bool reset = UiReset(v, def);
    const bool modified = !(v == def);
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    if (modified) {
        const float u = UiScale();
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(a.x - 8.0f * u, (a.y + b.y) * 0.5f),
                                                    2.5f * u, ui::U(ui::col::Modified));
    }
    UiLastResetRow() = { a, ImGui::GetFrameCount(), modified };
    return reset;
}

// ---- Delayed hover tooltips -------------------------------------------------
// Gated by Settings::showTooltips (synced once per frame from the controls
// window). The ForTooltip flag applies the stationary + delay policy set on
// ImGuiIO in main.cpp, so tooltips never flash during ordinary mousing.

inline bool& UiTipsEnabled() { static bool on = true; return on; }

// While >= 0, tooltips open to the left of this x (the settings sidebar sets
// it to its own left edge), so a row's tooltip doesn't cover the rows around
// it. Falls back to the mouse position when there is no room on that side.
inline float& UiTipDockX() { static float x = -1.0f; return x; }

// A tooltip would cover what its control changes, so pressing a mouse button
// puts every tooltip away, and the control that was pressed keeps its own away
// until the pointer has left it: the rectangle that pointer has to leave.
struct UiTipQuiet { ImVec2 min{}, max{}; bool set = false; };
inline UiTipQuiet& UiTipQuietZone() { static UiTipQuiet q; return q; }

// Call right after a widget (and its UiReset) to attach its explanation.
// zoneMin/zoneMax: the control the widget is part of, when that is more than
// the widget itself (one segment of a segmented control).
inline void UiTip(const char* text, ImVec2 zoneMin, ImVec2 zoneMax) {
    if (!UiTipsEnabled()) return;
    UiTipQuiet& quiet = UiTipQuietZone();
    const bool anyDown = ImGui::IsAnyMouseDown();
    if (anyDown) {
        bool pressed = false;  // this frame, any button
        for (int b = 0; b < ImGuiMouseButton_COUNT; ++b) pressed |= ImGui::IsMouseClicked(b);
        if (pressed && ImGui::IsMouseHoveringRect(zoneMin, zoneMax)) quiet = { zoneMin, zoneMax, true };
        return;
    }
    // The pointer has left the pressed control. Checked by every caller, on
    // the bare rectangle: that control may have scrolled away or be in
    // another window by now. (Not while a button is down: a drag that wanders
    // off the control and back is not leaving it.)
    if (quiet.set && !ImGui::IsMouseHoveringRect(quiet.min, quiet.max, false)) quiet.set = false;
    if (quiet.set && quiet.min.x == zoneMin.x && quiet.min.y == zoneMin.y &&
        quiet.max.x == zoneMax.x && quiet.max.y == zoneMax.y) return;
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) return;
    const float u = UiScale();
    const float wrapW = ImGui::GetFontSize() * 19.0f;
    // A row that UiResetRow just handled also gets the reset hint.
    const ImVec2 rowMin = ImGui::GetItemRectMin();
    const UiResetMark& mark = UiLastResetRow();
    const bool resettable = mark.frame == ImGui::GetFrameCount() && rowMin.x == mark.rowMin.x && rowMin.y == mark.rowMin.y;
    const float dockX = UiTipDockX();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (dockX >= 0.0f && vp->WorkSize.y > 0 && dockX - 10.0f * u - (wrapW + 26.0f * u) > vp->WorkPos.x) {
        const float y = std::clamp(rowMin.y - 4.0f * u, vp->WorkPos.y, vp->WorkPos.y + vp->WorkSize.y);
        // An explicit popup position bypasses ImGui's viewport clamping.
        ImGui::SetNextWindowPos(ImVec2(dockX - 10.0f * u, y), ImGuiCond_Always, ImVec2(1.0f, (y - vp->WorkPos.y) / vp->WorkSize.y));
    }
    // Same shape as the menus (tooltips take the window rounding, not the
    // popup one).
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(13.0f * u, 10.0f * u));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f * u);
    if (ImGui::BeginTooltip()) {
        ImGui::PushTextWrapPos(wrapW);
        ImGui::TextUnformatted(text);
        if (resettable) {
            ImGui::Dummy(ImVec2(0.0f, 2.0f * u));
            ImGui::PushFont(ui::Font(UiFont::Small));
            ImGui::PushStyleColor(ImGuiCol_Text, ui::C(mark.modified ? ui::col::Modified : ui::col::TextFaint));
            ImGui::TextUnformatted(mark.modified ? "Changed from its default. Right-click to reset."
                                                 : "Right-click to reset to the default.");
            ImGui::PopStyleColor();
            ImGui::PopFont();
        }
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    ImGui::PopStyleVar(2);
}
inline void UiTip(const char* text) { UiTip(text, ImGui::GetItemRectMin(), ImGui::GetItemRectMax()); }
