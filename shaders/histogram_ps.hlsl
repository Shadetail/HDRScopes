// Histogram render. X = nits (PQ), Y = pixel count. Modes: LRGB (4 stacked
// bands), overlaid, luma. X axis takes the pan/zoom transform; Y is the count.
#include "cell_range.hlsli"

cbuffer GCB : register(b0)
{
    uint  gBins, gMode, gChanMask, gColorize;   // mode 0=LRGB rows,1=overlay,2=luma
    float gGain; float gUVScaleX, gUVOffX, gXAxisTop01; // X top (PQ pos01) for SDR-white zoom
    float gFootX, gRTW, _p1, _p2;
};

// Most bins visited for one pixel; a wider span is strided.
#define MAX_SPAN 16
Texture2D<uint> gHist : register(t0); // (gBins, 4)

struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VSOut VSMain(uint vid : SV_VertexID) {
    VSOut o; float2 uv = float2((vid << 1) & 2, vid & 2);
    o.uv = uv; o.pos = float4(uv.x * 2 - 1, 1 - uv.y * 2, 0, 1); return o;
}

static const float3 kC[4] = {
    float3(0.9,0.9,0.9), float3(1.0,0.18,0.18), float3(0.18,1.0,0.18), float3(0.3,0.55,1.0)
};

// Bar height from the fullest of bins [b0, b1]: an output pixel that stands
// for several bins (a plot narrower than the bin row) must not skip a spike
// that is one bin wide.
float H(uint row, int b0, int b1)
{
    uint m = 0;
    int step = (int)max(1u, (uint)(b1 - b0 + MAX_SPAN) / (uint)MAX_SPAN);
    for (int b = b0; b <= b1; b += step) m = max(m, gHist.Load(int3(b, row, 0)));
    return saturate(1.0 - exp(-(float)m * gGain));
}

float4 PSMain(VSOut i) : SV_Target
{
    float ux = gUVOffX + i.uv.x * gUVScaleX;
    float binScale = gXAxisTop01 * (gBins - 1);
    // This pixel's width in bins (taken before any branch). gFootX widens it
    // when the target is drawn more than 2x minified, where the display's 2x2
    // filter skips the texels between its taps.
    float w = gUVScaleX * binScale * gFootX / gRTW;
    if (ux < 0 || ux > 1) return float4(0, 0, 0, 1);
    // Map display X into PQ position, optionally zoomed to the SDR-white range.
    // Bin b covers [b - 0.5, b + 0.5); up to one bin per pixel that is the bin
    // under the centre, beyond it every bin whose centre is inside the pixel.
    float p = ux * binScale + 0.5;
    int b0, b1;
    precise float2 edges = (gUVOffX + PixelEdges(i.pos.x, gRTW, gFootX) * gUVScaleX) * binScale;
    CellRange(p, w, edges, i.pos.x + 0.5 * gFootX >= gRTW, (int)gBins, b0, b1);
    float3 rgb = float3(0, 0, 0);

    if (gMode == 0) {
        // 4 stacked bands top->bottom: L, R, G, B.
        float fb = i.uv.y * 4.0;
        uint band = min((uint)fb, 3u);
        float ly = frac(fb);             // 0 top .. 1 bottom of band
        float h = H(band, b0, b1);
        if ((1.0 - ly) <= h) rgb = kC[band];
        // faint band separators
        if (ly < 0.012) rgb = max(rgb, float3(0.15, 0.15, 0.15));
    } else if (gMode == 2) {
        float h = H(0, b0, b1);
        if ((1.0 - i.uv.y) <= h) rgb = float3(0.9, 0.9, 0.9);
    } else {
        for (uint ch = 1; ch <= 3; ++ch) {
            if (!(gChanMask & (1u << (ch - 1)))) continue;
            float h = H(ch, b0, b1);
            if ((1.0 - i.uv.y) <= h) rgb += gColorize ? kC[ch] : float3(0.5, 0.5, 0.5);
        }
    }
    return float4(rgb, 1.0);
}
