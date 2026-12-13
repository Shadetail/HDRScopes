// UI theme: palette, style metrics and the font roles.
//
// The DX11 backend writes ImGui vertex colors to the scRGB swapchain as-is,
// i.e. it treats them as LINEAR values (only the UI brightness is applied).
// Theme colors are therefore authored here as ordinary sRGB hex and
// linearized by ui::C / ui::U, so they display as designed. Vertex colors are
// 8-bit, which leaves few distinct levels near black once linearized: the dark
// neutrals below sit exactly on those levels (0x0d, 0x16, 0x1c, 0x22, 0x26,
// 0x2a, 0x2e, ...), and tinted darks are not available.
#pragma once

#include "imgui.h"
#include <cmath>

// Font roles, in the order BuildUiFonts (UiFonts.h) adds them to the atlas.
enum class UiFont { Body = 0, Bold, Small, SmallBold, Large, Tiny, TinyBold, Micro };

namespace ui {

inline ImFont* Font(UiFont f) {
    ImFontAtlas* a = ImGui::GetIO().Fonts;
    const int i = (int)f;
    // The fallback atlases (no Segoe UI on the system) hold a single font.
    return i < a->Fonts.Size ? a->Fonts[i] : a->Fonts[0];
}

inline float SrgbToLinear(float v) {
    return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f);
}

// sRGB hex (0xRRGGBB) -> the linear color the backend expects.
inline ImVec4 C(unsigned rgb, float a = 1.0f) {
    return ImVec4(SrgbToLinear(((rgb >> 16) & 0xFF) / 255.0f),
                  SrgbToLinear(((rgb >> 8) & 0xFF) / 255.0f),
                  SrgbToLinear((rgb & 0xFF) / 255.0f), a);
}
// Same as a packed draw-list color. Goes through the style alpha, so chrome
// drawn with it fades together with the widgets around it.
inline ImU32 U(unsigned rgb, float a = 1.0f) { return ImGui::GetColorU32(C(rgb, a)); }

// ---- palette (sRGB) ----------------------------------------------------------
namespace col {
constexpr unsigned Bg         = 0x000000;  // plots and the window behind them
constexpr unsigned Panel      = 0x0d0d0d;  // settings sidebar
constexpr unsigned Raised     = 0x161616;  // popups, segmented wells
constexpr unsigned Control    = 0x1c1c1c;  // inputs, buttons
constexpr unsigned ControlHov = 0x262626;
constexpr unsigned ControlAct = 0x2e2e2e;
constexpr unsigned Line       = 0x262626;  // hairlines, dividers
constexpr unsigned Border     = 0x313131;  // control outlines
constexpr unsigned BorderHi   = 0x454545;
constexpr unsigned Text       = 0xf2f2f2;
constexpr unsigned TextDim    = 0xb4b4b4;  // labels
constexpr unsigned TextFaint  = 0x969696;  // captions, units, hints
constexpr unsigned Accent     = 0xf5f5f5;  // "on" state
constexpr unsigned OnAccent   = 0x0d0d0d;  // content drawn on the accent
constexpr unsigned Modified   = 0xf0a020;  // changed-from-default mark
}

// Fills a fresh style (1x metrics; the caller applies ScaleAllSizes).
inline void ApplyTheme(ImGuiStyle& st) {
    st.WindowPadding     = ImVec2(16, 12);
    st.FramePadding      = ImVec2(9, 5);
    st.ItemSpacing       = ImVec2(8, 7);
    st.ItemInnerSpacing  = ImVec2(6, 4);
    st.IndentSpacing     = 14;
    st.ScrollbarSize     = 10;
    st.GrabMinSize       = 12;
    st.WindowRounding    = 0;
    st.ChildRounding     = 0;
    st.FrameRounding     = 6;
    st.PopupRounding     = 8;
    st.ScrollbarRounding = 6;
    st.GrabRounding      = 6;
    st.WindowBorderSize  = 1;
    st.ChildBorderSize   = 0;
    st.PopupBorderSize   = 1;
    st.FrameBorderSize   = 1;
    st.SeparatorTextBorderSize = 1;
    st.WindowTitleAlign  = ImVec2(0.0f, 0.5f);

    ImVec4* c = st.Colors;
    const ImVec4 none(0, 0, 0, 0);
    c[ImGuiCol_Text]                 = C(col::Text);
    c[ImGuiCol_TextDisabled]         = C(col::TextFaint);
    c[ImGuiCol_WindowBg]             = C(col::Panel);
    c[ImGuiCol_ChildBg]              = none;
    c[ImGuiCol_PopupBg]              = C(col::Raised);
    c[ImGuiCol_Border]               = C(col::Border);
    c[ImGuiCol_BorderShadow]         = none;
    c[ImGuiCol_FrameBg]              = C(col::Control);
    c[ImGuiCol_FrameBgHovered]       = C(col::ControlHov);
    c[ImGuiCol_FrameBgActive]        = C(col::ControlAct);
    c[ImGuiCol_TitleBg]              = C(col::Raised);
    c[ImGuiCol_TitleBgActive]        = C(col::Raised);
    c[ImGuiCol_TitleBgCollapsed]     = C(col::Raised);
    c[ImGuiCol_MenuBarBg]            = C(col::Raised);
    c[ImGuiCol_ScrollbarBg]          = none;
    c[ImGuiCol_ScrollbarGrab]        = C(col::ControlAct);
    c[ImGuiCol_ScrollbarGrabHovered] = C(0x3d3d3d);
    c[ImGuiCol_ScrollbarGrabActive]  = C(0x4a4a4a);
    c[ImGuiCol_CheckMark]            = C(col::Accent);
    c[ImGuiCol_SliderGrab]           = C(0xdcdcdc);
    c[ImGuiCol_SliderGrabActive]     = C(0xffffff);
    c[ImGuiCol_Button]               = C(col::Control);
    c[ImGuiCol_ButtonHovered]        = C(col::ControlHov);
    c[ImGuiCol_ButtonActive]         = C(col::ControlAct);
    c[ImGuiCol_Header]               = C(col::ControlHov);
    c[ImGuiCol_HeaderHovered]        = C(col::ControlHov);
    c[ImGuiCol_HeaderActive]         = C(col::ControlAct);
    c[ImGuiCol_Separator]            = C(col::Line);
    c[ImGuiCol_SeparatorHovered]     = C(col::BorderHi);
    c[ImGuiCol_SeparatorActive]      = C(col::BorderHi);
    c[ImGuiCol_ResizeGrip]           = none;
    c[ImGuiCol_ResizeGripHovered]    = none;
    c[ImGuiCol_ResizeGripActive]     = none;
    c[ImGuiCol_TextSelectedBg]       = C(0xffffff, 0.22f);
    c[ImGuiCol_NavHighlight]         = C(0xffffff, 0.55f);
    c[ImGuiCol_DragDropTarget]       = C(col::Accent);
    c[ImGuiCol_ModalWindowDimBg]     = C(0x000000, 0.55f);
}

} // namespace ui
