// Common scope interface. Each scope: runs a compute pass over the captured
// scRGB texture, renders its graph into an offscreen RT, and draws an ImGui
// overlay (graticule/labels/probe) on top. A ScopePanel hosts one scope.
#pragma once

#include "util/Common.h"
#include "util/Primaries.h"
#include "util/Settings.h"
#include "imgui.h"
#include <d3d11.h>

struct ScopeInput {
    ID3D11ShaderResourceView* srcSRV = nullptr;  // possibly source-blurred
    ID3D11ShaderResourceView* rawSRV = nullptr;  // unblurred original (for extents)
    UINT srcW = 0, srcH = 0;
    int  cropX = 0, cropY = 0, cropW = 0, cropH = 0;
    float sdrWhiteNits = 200.0f; // captured monitor's SDR white (for vectorscope normalize)
    // Primaries the RGB channels are measured in (Settings::rgbPrimaries, with
    // auto resolved for this source).
    primaries::Space rgbPrimaries = primaries::Rec709;
};

// Per-frame geometry + environment handed to render/overlay.
struct ScopeFrame {
    ImVec2 graphP0{}, graphP1{};   // screen rect of the graph image (inside margins)
    bool   graphHovered = false;    // pointer over this graph and clear of UI controls
    float  zoom = 1.0f, panX = 0.0f, panY = 0.0f; // pan in UV units
    float  sdrWhiteNits = 200.0f;
    bool   probeValid = false;      // a source pixel is under the cursor
    float  probeRGB[3] = { 0, 0, 0 }; // its sanitized scRGB value
    float  probeChannels[3] = { 0, 0, 0 }; // its R, G, B in ScopeInput::rgbPrimaries, as the
                                    // waveform, histogram and readout show them
    float  probeU = 0, probeV = 0;  // its 0..1 position within the crop region
    float  probeRadius = 24.0f;     // marker radius (px), already fitted to the panel
    float  controlsAlpha = 1.0f;    // floating controls' fade (View > Opacity when idle), for
                                    // drag handles a scope draws on its own plot
};

// A line at an exact plot position. ImDrawList::AddLine shifts both ends by
// (0.5, 0.5), which is right for integer pixel indices but puts a graticule or
// marker line half a pixel off the trace, the envelope and the probe rings,
// which are all placed at continuous screen positions.
inline void DrawPlotLine(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 col, float thickness) {
    const ImVec2 points[] = { a, b };
    dl->AddPolyline(points, 2, col, 0, thickness);
}

// How many render-target texels wide a plotted cell must be drawn so that the
// panel cannot miss it. The target is shown at panel size through a 2x2
// filter, r texels per panel pixel. At exactly 2x or 4x the taps keep one
// phase, and r - 1 texels put a cell under a tap at half weight or more. At
// fractional ratios (even 4096 / 2047) the phase drifts across the
// panel: a cell F texels wide is then only sure of (F + 1 - r) / 2 of a tap's
// weight, so F is the smallest whole number that keeps that above 3/8.
inline float ResolveFootprint(float targetPx, float panelPx) {
    const float r = targetPx / (panelPx > 1.0f ? panelPx : 1.0f);
    if (r <= 1.0f) return 1.0f;
    if (r == 2.0f || r == 4.0f) return r - 1.0f;
    const float need = r - 0.25f;
    const float f = (float)(int)need;
    return f < need ? f + 1.0f : f;
}

// Hovered-pixel marker: a thin colored ring over a dark rim, so it stays
// readable on top of bright traces without hiding the data at its center.
inline void DrawProbeRing(ImDrawList* dl, ImVec2 c, float r, ImU32 col) {
    dl->AddCircle(c, r, IM_COL32(0, 0, 0, 235), 0, 5.0f);
    dl->AddCircle(c, r, col, 0, 2.0f);
}

// Small label on a dark plate, for annotations that sit on top of plot data.
inline void DrawPlotTag(ImDrawList* dl, ImVec2 p, ImU32 col, const char* txt) {
    const ImVec2 ts = ImGui::CalcTextSize(txt);
    dl->AddRectFilled(ImVec2(p.x - 4.0f, p.y - 1.0f), ImVec2(p.x + ts.x + 4.0f, p.y + ts.y + 1.0f), IM_COL32(0, 0, 0, 185), 3.0f);
    dl->AddText(p, col, txt);
}

// Room (1x px) a panel keeps around a scope's graph. Graphs run under the
// panel's floating controls, which fade while the cursor is away. The pixel /
// peak readout does not fade, so a scope whose top edge carries data names a
// larger top margin for the panel the readout is over.
struct Margins {
    float l = 0, r = 0, t = 0, b = 0;
    float tReadout = 0;  // top margin under the readout (when larger than t)
};
// What tReadout usually is: the height of the floating controls' row (the
// chips' top inset, their height and the same gap again, in main.cpp).
constexpr float kControlsRow = 46.0f;

// Screen rectangle of a control that floats over the plots.
struct ControlRect { ImVec2 min, max; };

class IScope {
public:
    virtual ~IScope() {}
    virtual const char* Name() const = 0;
    virtual bool Init(ID3D11Device*) = 0;

    // Margins (px) the panel should reserve around the graph for labels.
    virtual Margins GetMargins(const Settings&) const { return {}; }
    // Some scopes (CIE/vector) want a square graph; return aspect or 0 for free.
    virtual float AspectRatio() const { return 0.0f; }

    virtual void Compute(const ScopeInput&, const Settings&) = 0;
    virtual void Render(UINT outW, UINT outH, const ScopeFrame&, const Settings&) = 0;
    virtual ID3D11ShaderResourceView* Result() const = 0;
    // Non-const Settings so overlays can handle interaction (ref-line drag, etc).
    virtual void DrawOverlay(ImDrawList*, const ScopeFrame&, Settings&) = 0;
    // The handles this frame's DrawOverlay put on the plot (the waveform's
    // reference-line tags), for the floating readout to keep clear of. Null
    // when there are none.
    virtual const std::vector<ControlRect>* PlotHandles() const { return nullptr; }
    virtual void DrawControls(Settings&) = 0;
    virtual void Shutdown() = 0;
};
