#include "scope/CIEScope.h"
#include "scope/ChromaMath.h"
#include "util/UiKit.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace {
// CIE 1931 2-deg spectral locus (xy), 380..700nm @ 5nm for a smooth horseshoe.
const double kLocus[][2] = {
    {0.1741,0.0050},{0.1740,0.0050},{0.1738,0.0049},{0.1736,0.0049},{0.1733,0.0048},
    {0.1730,0.0048},{0.1726,0.0048},{0.1721,0.0048},{0.1714,0.0051},{0.1703,0.0058},
    {0.1689,0.0069},{0.1669,0.0086},{0.1644,0.0109},{0.1611,0.0138},{0.1566,0.0177},
    {0.1510,0.0227},{0.1440,0.0297},{0.1355,0.0399},{0.1241,0.0578},{0.1096,0.0868},
    {0.0913,0.1327},{0.0687,0.2007},{0.0454,0.2950},{0.0235,0.4127},{0.0082,0.5384},
    {0.0039,0.6548},{0.0139,0.7502},{0.0389,0.8120},{0.0743,0.8338},{0.1142,0.8262},
    {0.1547,0.8059},{0.1929,0.7816},{0.2296,0.7543},{0.2658,0.7243},{0.3016,0.6923},
    {0.3373,0.6589},{0.3731,0.6245},{0.4087,0.5896},{0.4441,0.5547},{0.4788,0.5202},
    {0.5125,0.4866},{0.5448,0.4544},{0.5752,0.4242},{0.6029,0.3965},{0.6270,0.3725},
    {0.6482,0.3514},{0.6658,0.3340},{0.6801,0.3197},{0.6915,0.3083},{0.7006,0.2993},
    {0.7079,0.2920},{0.7140,0.2859},{0.7190,0.2809},{0.7230,0.2770},{0.7260,0.2740},
    {0.7283,0.2717},{0.7300,0.2700},{0.7311,0.2689},{0.7320,0.2680},{0.7327,0.2673},
    {0.7334,0.2666},{0.7340,0.2660},{0.7344,0.2656},{0.7347,0.2653},
};
struct Tri { double r[2], g[2], b[2]; ImU32 col; const char* name; };

// Densify the locus with a centripetal Catmull-Rom spline (Barry-Goldman
// form). The 5nm table is exact but its chords show where chromaticity sweeps
// fast per wavelength (the cyan-green upper-left edge); interpolating keeps
// every table point and curves smoothly between them. Built once at startup.
std::vector<std::array<double, 2>> BuildSmoothLocus() {
    using P2 = std::array<double, 2>;
    const int n = (int)(sizeof(kLocus) / sizeof(kLocus[0]));
    const int K = 16;  // subdivisions per segment (keeps joints sub-degree even zoomed)
    auto P = [&](int i) { i = std::clamp(i, 0, n - 1); return P2{ kLocus[i][0], kLocus[i][1] }; };
    auto dist = [](const P2& a, const P2& b) { return std::hypot(a[0] - b[0], a[1] - b[1]); };
    auto lerp = [](const P2& a, const P2& b, double u) { return P2{ a[0] + (b[0] - a[0]) * u, a[1] + (b[1] - a[1]) * u }; };
    std::vector<P2> out;
    out.reserve((size_t)(n - 1) * K + 1);
    for (int i = 0; i + 1 < n; ++i) {
        P2 p0 = P(i - 1), p1 = P(i), p2 = P(i + 1), p3 = P(i + 2);
        double t0 = 0;
        double t1 = t0 + std::sqrt(dist(p0, p1));  // centripetal: alpha = 0.5
        double t2 = t1 + std::sqrt(dist(p1, p2));
        double t3 = t2 + std::sqrt(dist(p2, p3));
        if (t2 - t1 < 1e-9) { out.push_back(p1); continue; }  // duplicate point
        for (int k = 0; k < K; ++k) {
            double t = t1 + (t2 - t1) * k / K;
            P2 A1 = (t1 - t0 > 1e-9) ? lerp(p0, p1, (t - t0) / (t1 - t0)) : p1;
            P2 A2 = lerp(p1, p2, (t - t1) / (t2 - t1));
            P2 A3 = (t3 - t2 > 1e-9) ? lerp(p2, p3, (t - t2) / (t3 - t2)) : p2;
            P2 B1 = (t2 - t0 > 1e-9) ? lerp(A1, A2, (t - t0) / (t2 - t0)) : A2;
            P2 B2 = (t3 - t1 > 1e-9) ? lerp(A2, A3, (t - t1) / (t3 - t1)) : A2;
            out.push_back(lerp(B1, B2, (t - t1) / (t2 - t1)));
        }
    }
    out.push_back(P(n - 1));
    return out;
}
}

// xy -> plot[0,1]^2 matching the shader's MapPoint for the active diagram.
static ImVec2 XyToPlot(double x, double y, int mode, float minX, float maxX, float minY, float maxY) {
    if (mode == 1) return ImVec2((float)((x - minX) / (maxX - minX)), (float)(1.0 - (y - minY) / (maxY - minY)));
    double up, vp; chroma::xyToUv(x, y, up, vp);
    return ImVec2((float)((up - minX) / (maxX - minX)), (float)(1.0 - (vp - minY) / (maxY - minY)));
}

void CIEScope::DrawOverlay(ImDrawList* dl, const ScopeFrame& f, Settings& s) {
    PlotRange r = Range(s);
    const ImVec2 g0 = f.graphP0, g1 = f.graphP1;
    const float W = g1.x - g0.x, H = g1.y - g0.y;
    auto S = [&](ImVec2 p) {
        return ImVec2(g0.x + (p.x - f.panX) * f.zoom * W, g0.y + (p.y - f.panY) * f.zoom * H);
    };
    dl->PushClipRect(g0, g1, true);
    auto XY = [&](double x, double y) { return S(XyToPlot(x, y, r.mode, r.minX, r.maxX, r.minY, r.maxY)); };
    const ImU32 col = ImGui::GetColorU32(ImVec4(s.graticuleColor.x, s.graticuleColor.y, s.graticuleColor.z, s.graticuleOpacity * 0.8f));
    const ImU32 colText = ImGui::GetColorU32(ImVec4(0.82f, 0.82f, 0.82f, std::max(0.8f, s.graticuleOpacity)));

    // Spectral locus, spline-densified (closed with the straight line of
    // purples, which is a real straight edge and must not be smoothed).
    static const std::vector<std::array<double, 2>> kSmooth = BuildSmoothLocus();
    std::vector<ImVec2> loc; loc.reserve(kSmooth.size() + 1);
    for (const auto& p : kSmooth) loc.push_back(XY(p[0], p[1]));
    loc.push_back(loc.front());
    dl->AddPolyline(loc.data(), (int)loc.size(), col, 0, 1.0f);

    // Gamut triangles.
    Tri tris[3] = {
        // Three clearly different hues, so the legend can be matched by eye.
        { {0.640,0.330},{0.300,0.600},{0.150,0.060}, IM_COL32(215,215,215,230), "Rec.709" },
        { {0.680,0.320},{0.265,0.690},{0.150,0.060}, IM_COL32( 70,140,255,235), "P3" },
        { {0.708,0.292},{0.170,0.797},{0.131,0.046}, IM_COL32( 40,220,120,235), "Rec.2020" },
    };
    bool show[3] = { s.cieShowRec709, s.cieShowP3, s.cieShowRec2020 };
    for (int i = 0; i < 3; ++i) {
        if (!show[i]) continue;
        ImVec2 R = XY(tris[i].r[0], tris[i].r[1]);
        ImVec2 G = XY(tris[i].g[0], tris[i].g[1]);
        ImVec2 B = XY(tris[i].b[0], tris[i].b[1]);
        dl->AddTriangle(R, G, B, tris[i].col, 1.4f);
    }
    // Legend in a corner the diagram leaves empty: top-right for xy, bottom-
    // right for u'v' (names at the triangles' corners would sit on each
    // other's edges). Dropped when the plot is too small to spare the corner.
    // The top one starts below the toolbar, which a top-right panel's plot
    // runs under. A key to the diagram rather than part of the measurement,
    // it fades with the floating controls while the cursor is away.
    const float u = UiScale();
    const float fade = std::clamp(f.controlsAlpha, 0.0f, 1.0f);
    auto faded = [fade](ImU32 c) {
        const ImU32 a = (ImU32)((float)((c >> IM_COL32_A_SHIFT) & 0xFF) * fade + 0.5f);
        return (c & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
    };
    if (std::min(W, H) >= 230.0f * u && f.zoom <= 1.001f && fade > 0.0f) {
        const float lineH = ImGui::GetFontSize() + 3.0f * u, sw = 14.0f * u;
        float maxW = 0.0f; int rows = 0;
        for (int i = 0; i < 3; ++i) if (show[i]) { maxW = std::max(maxW, ImGui::CalcTextSize(tris[i].name).x); ++rows; }
        const float x = g1.x - 8.0f * u - maxW;
        // (the bottom corner keeps clear of the FPS counter in a corner panel)
        float y = r.mode == 1 ? g0.y + 30.0f * u : g1.y - 28.0f * u - lineH * (float)rows;
        for (int i = 0; i < 3; ++i) {
            if (!show[i]) continue;
            const float cy = floorf(y + ImGui::GetFontSize() * 0.5f) + 0.5f;
            dl->AddLine(ImVec2(x - 7.0f * u - sw, cy), ImVec2(x - 7.0f * u, cy), faded(tris[i].col), 2.0f);
            dl->AddText(ImVec2(x, y), faded(colText), tris[i].name);
            y += lineH;
        }
    }

    // D65 white point.
    ImVec2 wp = XY(0.3127, 0.3290);
    dl->AddCircle(wp, 3.5f, colText, 12, 1.5f);

    // Hover probe point.
    if (s.showHoverProbe && f.probeValid) {
        double X = 0.4123908 * f.probeRGB[0] + 0.3575843 * f.probeRGB[1] + 0.1804808 * f.probeRGB[2];
        double Y = 0.2126390 * f.probeRGB[0] + 0.7151687 * f.probeRGB[1] + 0.0721923 * f.probeRGB[2];
        double Z = 0.0193308 * f.probeRGB[0] + 0.1191948 * f.probeRGB[1] + 0.9505322 * f.probeRGB[2];
        double sum = X + Y + Z;
        if (sum > 1e-6) {
            ImVec2 p = XY(X / sum, Y / sum);
            DrawProbeRing(dl, p, f.probeRadius, IM_COL32(255, 255, 255, 255));
        }
    }
    dl->PopClipRect();
}

void CIEScope::DrawControls(Settings& s) {
    const float u = UiScale();
    static const char* kDiagrams[] = { "xy (1931)", "u'v' (1976)" };
    ui::SegmentedRow("Diagram", &s.cieDiagram, kDiagrams, 2);
    UiResetRow(s.cieDiagram, UiDefaults().cieDiagram);
    UiTip("xy (1931) is the classic horseshoe diagram; u'v' (1976) spaces colors "
          "more perceptually evenly.");
    ui::BeginRow("Gamuts");
    struct G { const char* name; bool* v; bool def; };
    const G gamuts[3] = { { "Rec.709", &s.cieShowRec709, UiDefaults().cieShowRec709 },
                          { "P3", &s.cieShowP3, UiDefaults().cieShowP3 },
                          { "Rec.2020", &s.cieShowRec2020, UiDefaults().cieShowRec2020 } };
    ui::AlignRowRight(ui::ChipWidth("Rec.709") + ui::ChipWidth("P3") + ui::ChipWidth("Rec.2020") + 12.0f * u);
    for (int i = 0; i < 3; ++i) {
        if (i > 0) ImGui::SameLine(0.0f, 6.0f * u);
        if (ui::Chip(gamuts[i].name, *gamuts[i].v)) *gamuts[i].v = !*gamuts[i].v;
        UiReset(*gamuts[i].v, gamuts[i].def);
    }
    ui::EndRow();
    ui::ToggleRow("Colorize", &s.cieColorize);
    UiResetRow(s.cieColorize, UiDefaults().cieColorize);
    UiTip("Tint the plot with the source pixels' actual colors instead of drawing "
          "it monochrome.");
    ui::GainRow("Brightness", &s.cieGain, 0.00005f, 1.0f);
    UiResetRow(s.cieGain, UiDefaults().cieGain);
    UiTip("How much each pixel hit brightens the plot (log scale). Raise it for "
          "small or dark sources, lower it for busy content.");
    // (typed values included: the radius sizes a per-pixel neighborhood search)
    if (ui::SliderIntRow("Dot size", &s.chromaDotRadius, 0, 6)) s.chromaDotRadius = std::clamp(s.chromaDotRadius, 0, 6);
    UiResetRow(s.chromaDotRadius, UiDefaults().chromaDotRadius);
    UiTip("Thicken each plotted point by this many pixels - makes sparse traces "
          "easier to see (shared with the vectorscope).");
    ui::ToggleRow("Gamut outline", &s.cieExtents);
    UiResetRow(s.cieExtents, UiDefaults().cieExtents);
    UiTip("Outline the outermost chromaticity excursions (the extents) - the "
          "source's actual gamut footprint - even where the trace is too faint to see.");
    if (s.cieExtents) {
        ui::BeginSub();
        ui::PercentRow("Opacity", &s.cieExtentsOpacity);
        UiResetRow(s.cieExtentsOpacity, UiDefaults().cieExtentsOpacity);
        ui::EndSub();
    }
}
