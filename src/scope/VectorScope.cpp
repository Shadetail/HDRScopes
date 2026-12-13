#include "scope/VectorScope.h"
#include "scope/ChromaMath.h"
#include "util/UiKit.h"
#include <cmath>

// Piecewise sRGB encode (sign/range preserving) — mirrors the compute shader.
static double SrgbEncode(double x) {
    double a = std::fabs(x);
    double v = (a <= 0.0031308) ? (12.92 * a) : (1.055 * std::pow(a, 1.0 / 2.4) - 0.055);
    return (x < 0 ? -v : v);
}

// Per-channel encode matching chroma_cs: PQ (absolute nits, sign preserving)
// or the SDR code value (sRGB-encoded, normalized to SDR white).
static double Encode(double x, double sdrNorm, bool usePQ) {
    if (usePQ) {
        double v = pq::LinearToPQ(std::fabs(x));
        return (x < 0 ? -v : v);
    }
    return SrgbEncode(x / std::max(sdrNorm, 1e-4));
}

// scRGB (with given SDR-white) -> Y'CbCr plot point [0,1]^2, matching chroma_cs.
static ImVec2 ScrgbToPlot(double r, double g, double b, double sdrNorm, bool usePQ, float scale) {
    double rp = Encode(r, sdrNorm, usePQ), gp = Encode(g, sdrNorm, usePQ), bp = Encode(b, sdrNorm, usePQ);
    double cb, cr; chroma::Rec709YCbCr(rp, gp, bp, cb, cr);
    return ImVec2((float)(0.5 + cb * scale), (float)(0.5 - cr * scale));
}

void VectorScope::DrawOverlay(ImDrawList* dl, const ScopeFrame& f, Settings& s) {
    const ImVec2 g0 = f.graphP0, g1 = f.graphP1;
    const float W = g1.x - g0.x, H = g1.y - g0.y;
    auto P = [&](ImVec2 p) {
        return ImVec2(g0.x + (p.x - f.panX) * f.zoom * W, g0.y + (p.y - f.panY) * f.zoom * H);
    };
    const ImU32 col = ImGui::GetColorU32(ImVec4(s.graticuleColor.x, s.graticuleColor.y, s.graticuleColor.z, s.graticuleOpacity));
    const ImU32 colText = ImGui::GetColorU32(ImVec4(0.82f, 0.82f, 0.82f, std::max(0.8f, s.graticuleOpacity)));
    const float u = UiScale();
    dl->PushClipRect(g0, g1, true);

    ImVec2 c = P(ImVec2(0.5f, 0.5f));
    float radius = std::min(W, H) * 0.5f * f.zoom;
    dl->AddCircle(c, radius, col, 96, 1.0f);
    DrawPlotLine(dl, ImVec2(c.x - radius, c.y), ImVec2(c.x + radius, c.y), col, 1.0f);
    DrawPlotLine(dl, ImVec2(c.x, c.y - radius), ImVec2(c.x, c.y + radius), col, 1.0f);

    // Exact Rec.709 color-bar targets (Cb,Cr from the standard matrix): labelled
    // brackets at 75% amplitude (where 75% bars land), smaller ones at 100%.
    // Amplitudes are positions in Cb/Cr space, so they hold for both encodings —
    // what changes with the encoding is which signal reaches them.
    struct T { double rp, gp, bp; const char* n; ImU32 c; };
    const T prim[] = {
        { 1, 0, 0, "R", IM_COL32(255,90,90,255) },
        { 1, 1, 0, "Yl", IM_COL32(230,230,90,255) },
        { 0, 1, 0, "G", IM_COL32(90,230,90,255) },
        { 0, 1, 1, "Cy", IM_COL32(90,230,230,255) },
        { 0, 0, 1, "B", IM_COL32(120,150,255,255) },
        { 1, 0, 1, "Mg", IM_COL32(230,120,230,255) },
    };
    // At 1:1 several 100% targets sit exactly on the plot edge; they are drawn
    // whole, reaching into the panel margin. Zoomed in, the plot clips them.
    const float edge = f.zoom <= 1.001f ? 8.0f * u : 0.0f;
    const ImVec2 t0(g0.x - edge, g0.y - edge), t1(g1.x + edge, g1.y + edge);
    dl->PushClipRect(t0, t1, false);
    for (auto& t : prim) {
        double cb, cr; chroma::Rec709YCbCr(t.rp, t.gp, t.bp, cb, cr);
        for (double sat : { 0.75, 1.0 }) {
            ImVec2 p = P(ImVec2((float)(0.5 + cb * sat * s.vectorScale), (float)(0.5 - cr * sat * s.vectorScale)));
            // Corner-bracket target box (all four corners), the 75% one
            // larger and named.
            const float b = ((sat == 0.75) ? 6.0f : 4.0f) * u, k = b * 0.5f;
            // Never half a bracket (it reads as a stray mark): a box the
            // target clip would cut is left out.
            if (p.x - b < t0.x || p.x + b > t1.x || p.y - b < t0.y || p.y + b > t1.y) continue;
            for (int sx = -1; sx <= 1; sx += 2)
                for (int sy = -1; sy <= 1; sy += 2) {
                    const ImVec2 c0(p.x + sx * b, p.y + sy * b);
                    DrawPlotLine(dl, c0, ImVec2(c0.x - sx * k, c0.y), t.c, 1.3f);
                    DrawPlotLine(dl, c0, ImVec2(c0.x, c0.y - sy * k), t.c, 1.3f);
                }
            if (sat == 0.75) {
                const ImVec2 ts = ImGui::CalcTextSize(t.n);
                dl->AddText(ImVec2(p.x + b + 5.0f * u, p.y - ts.y * 0.5f), colText, t.n);
            }
        }
    }
    dl->PopClipRect();

    // PQ mode: dots where 100% SDR primaries land at the current SDR-white level
    // (well inside the fixed targets — orientation aid, nonstandard).
    if (s.vectorPQ && s.vectorSdrMarkers) {
        const double sdrNorm = f.sdrWhiteNits / 80.0;
        for (auto& t : prim) {
            ImVec2 p = P(ScrgbToPlot(t.rp * sdrNorm, t.gp * sdrNorm, t.bp * sdrNorm, 1.0, true, s.vectorScale));
            dl->AddCircleFilled(p, 2.0f, (t.c & 0x00FFFFFF) | 0xA0000000);
        }
    }

    // Skin-tone / I-line at a configurable angle (math convention, Y up).
    if (s.vectorShowSkin) {
        double a = s.vectorSkinAngleDeg * 3.14159265358979 / 180.0;
        ImVec2 e = ImVec2(c.x + (float)std::cos(a) * radius, c.y - (float)std::sin(a) * radius);
        DrawPlotLine(dl, c, e, IM_COL32(255, 190, 150, 220), 1.4f);
    }

    // Hover probe point.
    if (s.showHoverProbe && f.probeValid) {
        ImVec2 p = P(ScrgbToPlot(f.probeRGB[0], f.probeRGB[1], f.probeRGB[2], f.sdrWhiteNits / 80.0, s.vectorPQ, s.vectorScale));
        DrawProbeRing(dl, p, f.probeRadius, IM_COL32(255, 255, 255, 255));
    }
    dl->PopClipRect();
}

void VectorScope::DrawControls(Settings& s) {
    static const char* kEnc[] = { "Rec.709 (SDR)", "PQ (HDR)" };
    int enc = s.vectorPQ ? 1 : 0;
    if (ui::SegmentedRow("Encoding", &enc, kEnc, 2)) s.vectorPQ = (enc == 1);
    UiResetRow(s.vectorPQ, UiDefaults().vectorPQ);
    UiTip("How pixels are encoded before the Y'CbCr chroma plot. PQ (HDR) works in "
          "absolute nits - right for HDR signals. Rec.709 (SDR) matches a classic "
          "SDR vectorscope.");
    if (s.vectorPQ) {
        ui::BeginSub();
        ui::ToggleRow("SDR primary markers", &s.vectorSdrMarkers);
        UiResetRow(s.vectorSdrMarkers, UiDefaults().vectorSdrMarkers);
        UiTip("Small markers showing where fully saturated SDR primaries and "
              "secondaries land at the current SDR-white level - an orientation aid "
              "(nonstandard), well inside the fixed 75%/100% targets.");
        ui::EndSub();
    }
    ui::ToggleRow("Colorize", &s.vectorColorize);
    UiResetRow(s.vectorColorize, UiDefaults().vectorColorize);
    UiTip("Tint the plot with the source pixels' actual colors instead of drawing "
          "it monochrome.");
    ui::GainRow("Brightness", &s.vectorGain, 0.00005f, 1.0f);
    UiResetRow(s.vectorGain, UiDefaults().vectorGain);
    UiTip("How much each pixel hit brightens the plot (log scale). Raise it for "
          "small or dark sources, lower it for busy content.");
    ui::SliderRow("Scale", &s.vectorScale, 0.06f, 1.0f, "%.2f");
    UiResetRow(s.vectorScale, UiDefaults().vectorScale);
    UiTip("Magnification of the chroma plane - the trace and the graticule targets "
          "scale together.");
    // (typed values included: the radius sizes a per-pixel neighborhood search)
    if (ui::SliderIntRow("Dot size", &s.chromaDotRadius, 0, 6)) s.chromaDotRadius = std::clamp(s.chromaDotRadius, 0, 6);
    UiResetRow(s.chromaDotRadius, UiDefaults().chromaDotRadius);
    UiTip("Thicken each plotted point by this many pixels - makes sparse traces "
          "easier to see (shared with the CIE scope).");
    ui::ToggleRow("Gamut outline", &s.vectorExtents);
    UiResetRow(s.vectorExtents, UiDefaults().vectorExtents);
    UiTip("Outline the outermost chroma excursions (the extents) - the source's "
          "actual color footprint - even where the trace is too faint to see.");
    if (s.vectorExtents) {
        ui::BeginSub();
        ui::PercentRow("Opacity", &s.vectorExtentsOpacity);
        UiResetRow(s.vectorExtentsOpacity, UiDefaults().vectorExtentsOpacity);
        ui::EndSub();
    }
    ui::ToggleRow("Skin tone line", &s.vectorShowSkin);
    UiResetRow(s.vectorShowSkin, UiDefaults().vectorShowSkin);
    UiTip("Reference line along the classic skin-tone hue (the \"I-line\"): skin of "
          "all complexions clusters along it, varying far more in saturation than "
          "in hue.");
    if (s.vectorShowSkin) {
        ui::BeginSub();
        ui::SliderRow("Angle", &s.vectorSkinAngleDeg, 90.0f, 160.0f, "%.1f\xC2\xB0");
        UiResetRow(s.vectorSkinAngleDeg, UiDefaults().vectorSkinAngleDeg);
        UiTip("Angle of the skin-tone line. No exact standard exists and tools "
              "disagree slightly, so it's adjustable.");
        ui::EndSub();
    }
}
