// Widget kit for the settings sidebar and the floating chrome: the app's own
// switches, sliders, segmented controls, chips and line icons, drawn on top of
// Dear ImGui's item/ID/input machinery (so keyboard nav, ctrl-click value
// entry, tooltips and the right-click reset keep working).
//
// Settings rows share one grid: label in a left column, control in a right
// column. Every *Row call leaves ONE last item covering the whole row, so
// UiResetRow / UiTip placed after it apply to the label and the control alike.
#pragma once

#include "util/UiReset.h"
#include "util/UiTheme.h"
#include "imgui.h"

namespace ui {

// ---- settings rows -----------------------------------------------------------
// Small uppercase caption that opens a group of rows.
void Section(const char* title);
// Small, faint, wrapped text (status lines, tips).
void Hint(const char* text);

// Dependent settings under the row above: indented, with a guide line tying
// them to their parent.
void BeginSub();
void EndSub();

// A row with custom content: BeginRow puts the label in the left column and
// leaves the cursor at the control column with the next item width set to fill
// it. EndRow closes the row (it becomes the last item).
void BeginRow(const char* label);
void EndRow();
// Inside a row: moves the cursor so content of this width ends at the row's
// right edge (where the switches sit).
void AlignRowRight(float contentW);
// Width a Chip with this label takes.
float ChipWidth(const char* label);

bool ToggleRow(const char* label, bool* v);
// display: optional text shown instead of the formatted value (the numeric
// format still drives ctrl-click / click-on-value text entry).
bool SliderRow(const char* label, float* v, float lo, float hi, const char* fmt = "%.2f",
               ImGuiSliderFlags flags = 0, const char* display = nullptr, float valueW = 0.0f);
bool SliderIntRow(const char* label, int* v, int lo, int hi, const char* fmt = "%d",
                  const char* display = nullptr, float valueW = 0.0f);
// A 0..1 value shown and edited as a percentage.
bool PercentRow(const char* label, float* v01);
// A 0..100 slider over a logarithmic gain range (the scopes' Brightness).
bool GainRow(const char* label, float* gain, float lo, float hi);
// tips: optional per-segment tooltip texts (entries may be null).
bool SegmentedRow(const char* label, int* v, const char* const* items, int n,
                  const char* const* tips = nullptr);
bool ComboRow(const char* label, int* v, const char* const* items, int n);

// Invisible hit target with the same keyboard focus indicator as a standard button.
bool HitButton(const char* id, ImVec2 size);

// ---- standalone widgets ------------------------------------------------------
bool Toggle(const char* id, bool* v);
bool Segmented(const char* id, int* v, const char* const* items, int n,
               const char* const* tips = nullptr);
// Themed combo (chevron instead of the arrow button) + its items.
bool BeginCombo(const char* id, const char* preview);
void EndCombo();
bool ComboItem(const char* label, bool selected);
// Toggle chip. onColor (a raw draw color, e.g. a channel color) tints the "on"
// state; 0 uses the neutral accent. Returns true when clicked.
bool Chip(const char* label, bool on, ImU32 onColor = 0);
// Text button; primary = filled accent.
bool Button(const char* label, const ImVec2& size = ImVec2(0, 0), bool primary = false);
// Button for an action that throws settings away: quiet, with a warning tint.
bool DangerButton(const char* label, const ImVec2& size = ImVec2(0, 0));
// ImGui::DragFloat styled as an input field: the value is left-aligned like
// text in a field, not centered like a button caption.
bool DragField(const char* id, float* v, float speed, float lo, float hi, const char* fmt, ImGuiSliderFlags flags = 0, const char* displayFmt = nullptr);
// Miniature of the scope layout (1, 2 or 4 panels, side by side or stacked)
// that picks a panel: the cells sit where the panels do.
bool PanelMap(const char* id, int* v, int count, bool stacked);
// Underlined tab strip across the available width.
bool Tabs(const char* id, int* v, const char* const* items, int n);

// ---- floating chrome ---------------------------------------------------------
// Dark translucent plate behind controls that sit on top of a scope.
void Plate(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float alpha = 0.90f);
// Menu popup at a screen position (open it with ImGui::OpenPopup); fill it
// with ComboItem and close with EndMenu.
bool BeginMenu(const char* id, ImVec2 pos);
void EndMenu();

enum class Icon { Single, Split, SplitStacked, Quad, Sliders, Gear, Chevron, Close, Check, Plus, Zoom };
void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 center, float size, ImU32 col);
// Flat button for toolbars: optional icon and/or text, highlighted when active.
bool ToolButton(const char* id, Icon icon, bool hasIcon, const char* text, bool active,
                ImVec2 size, unsigned textCol = col::Text);

} // namespace ui
