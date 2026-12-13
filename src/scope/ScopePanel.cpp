#include "scope/ScopePanel.h"
#include "scope/ScopeFactory.h"
#include "util/UiReset.h"
#include <algorithm>
#include <cmath>

void ScopePanel::EnsureScope(ScopeType want) {
    // (a type whose Init failed is not retried: its shaders would be
    // recompiled, and fail again, every frame)
    if (type_ == want && (scope_ || initFailed_)) return;
    if (scope_) scope_->Shutdown();
    scope_ = CreateScope(want);
    if (scope_ && !scope_->Init(device_)) scope_.reset();
    initFailed_ = !scope_;
    type_ = want;
}

void ScopePanel::Draw(int index, const ImVec2& panelP0, const ImVec2& panelP1,
                      const ScopeInput& input, Settings& s, float sdrWhiteNits,
                      const ScopeFrame& probe, float uiBrightness, bool overControls, float controlsAlpha) {
    if (!scope_) return;
    if (!input.srcSRV || input.srcW == 0 || input.srcH == 0 || input.cropW <= 0 || input.cropH <= 0) return;

    // Compute the histogram for this frame.
    scope_->Compute(input, s);

    // Lay out the graph rect inside the panel (reserve margins). Scopes return
    // margins in 1x px; scale here so label room tracks the UI scale.
    Margins m = scope_->GetMargins(s);
    const float mu = UiScale();
    ImVec2 g0(panelP0.x + m.l * mu, panelP0.y + m.t * mu);
    ImVec2 g1(panelP1.x - m.r * mu, panelP1.y - m.b * mu);
    // Snap the plot to whole screen pixels. The resolve shaders keep every
    // bin on screen only for the tap phase a whole-pixel rect gives: at 2x a
    // plot that starts a quarter pixel off is sampled at texel centres, which
    // skips every other texel and any one-texel trace on it, and a fractional
    // size lets that phase drift across the plot. Layout splits and scaled
    // margins produce such rects all the time. (Each edge is rounded on its
    // own: rounding an origin and a size could push the far edge a pixel out.)
    g0 = ImVec2(std::round(g0.x), std::round(g0.y));
    g1 = ImVec2(std::round(g1.x), std::round(g1.y));
    float gw = g1.x - g0.x, gh = g1.y - g0.y;
    float aspect = scope_->AspectRatio();
    if (aspect > 0.0f && gw > 0 && gh > 0) {
        // Centered square (or aspect) graph, still on whole pixels.
        float side = std::min(gw, gh * aspect);
        float w = std::floor(side), h = std::floor(side / aspect);
        g0 = ImVec2(g0.x + std::floor((gw - w) * 0.5f), g0.y + std::floor((gh - h) * 0.5f));
        g1 = ImVec2(g0.x + w, g0.y + h);
        gw = w; gh = h;
    }
    if (gw < 8 || gh < 8) return;

    // Supersample the offscreen RT then let ImGui's linear sampler downsample it
    // when drawn at panel size — anti-aliases the trace / zoom scaling.
    int ss = std::clamp(s.renderSupersample, 1, 4);
    UINT pw = (UINT)std::min((int)(gw * ss), 4096);
    UINT ph = (UINT)std::min((int)(gh * ss), 4096);

    ScopeFrame f;
    f.graphP0 = g0; f.graphP1 = g1;
    f.graphHovered = !overControls && ImGui::IsMouseHoveringRect(g0, g1) && ImGui::IsWindowHovered();
    f.zoom = std::max(1.0f, s.zoom[index]);
    f.panX = s.panX[index]; f.panY = s.panY[index];
    f.sdrWhiteNits = sdrWhiteNits;
    f.probeValid = probe.probeValid;
    f.probeRGB[0] = probe.probeRGB[0]; f.probeRGB[1] = probe.probeRGB[1]; f.probeRGB[2] = probe.probeRGB[2];
    f.probeChannels[0] = probe.probeChannels[0]; f.probeChannels[1] = probe.probeChannels[1]; f.probeChannels[2] = probe.probeChannels[2];
    f.probeU = probe.probeU; f.probeV = probe.probeV;
    // The marker size setting is the size in a roomy panel; small panels
    // (quad layout, small windows) shrink it so it doesn't swamp the plot.
    // The setting is in 1x pixels, like every other size in the UI.
    f.probeRadius = s.hoverCircleRadius * mu * std::clamp(std::min(gw, gh) / (800.0f * mu), 0.45f, 1.0f);
    f.controlsAlpha = controlsAlpha;

    scope_->Render(pw, ph, f, s);

    // Draw the graph image. Tint cancels the global UI brightness so the graph
    // keeps its true scRGB/HDR values.
    float t = (uiBrightness > 0.0001f) ? 1.0f / uiBrightness : 1.0f;
    ImU32 tint = ImGui::GetColorU32(ImVec4(t, t, t, 1.0f));
    ImGui::GetWindowDrawList()->AddImage((ImTextureID)scope_->Result(), g0, g1,
                                         ImVec2(0, 0), ImVec2(1, 1), tint);

    // Overlay (graticule, labels, probe, interaction).
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushFont(ui::Font(UiFont::SmallBold));  // axis labels and plot annotations
    scope_->DrawOverlay(dl, f, s);
    ImGui::PopFont();

    // Input: zoom-to-mouse + middle-drag pan over the graph. Require the host
    // window to be the hovered one so the settings sidebar and menus don't pass through.
    ImGuiIO& io = ImGui::GetIO();
    if (f.graphHovered && io.MouseWheel != 0.0f) {
        float z0 = std::max(1.0f, s.zoom[index]);
        float z1 = std::clamp(z0 * std::exp(io.MouseWheel * 0.15f), 1.0f, 64.0f);
        float s0 = 1.0f / z0, s1 = 1.0f / z1;
        float cux = (io.MousePos.x - g0.x) / gw;
        float cuy = (io.MousePos.y - g0.y) / gh;
        s.panX[index] += cux * (s0 - s1);
        s.panY[index] += cuy * (s0 - s1);
        s.zoom[index] = z1;
    }
    if (f.graphHovered && io.MouseDown[2]) {
        float sc = 1.0f / std::max(1.0f, s.zoom[index]);
        s.panX[index] -= io.MouseDelta.x / gw * sc;
        s.panY[index] -= io.MouseDelta.y / gh * sc;
    }
    float span = 1.0f / std::max(1.0f, s.zoom[index]);
    s.panX[index] = std::clamp(s.panX[index], 0.0f, std::max(0.0f, 1.0f - span));
    s.panY[index] = std::clamp(s.panY[index], 0.0f, std::max(0.0f, 1.0f - span));
}
