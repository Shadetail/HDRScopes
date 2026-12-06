// Waveform render-side resolve. Samples the uint bins texture, applies gain,
// colorize, channel mask, the pan/zoom transform and the SDR-white vertical
// axis scaling. Extents "points" style (0) is drawn here; the "white line"
// style is drawn CPU-side as a polyline. In luminance mode, colorize tints the
// trace by the real source colour accumulated per cell (Resolve-style).
//
// An output pixel that stands for several bins or columns (a panel smaller
// than the bin grid) shows the strongest of them, so a trace one bin thick is
// never skipped.

#include "cell_range.hlsli"

cbuffer GraphCB : register(b0)
{
    uint  gGraphCols, gBins, gChannels, gMode;   // mode 0=luma,1=rgb
    float gGain; uint gColorize; uint gExtentsPoints; uint gChanMask;
    float gUVScaleX, gUVScaleY, gUVOffX, gUVOffY;
    float gYAxisTop01; uint gExtentCols; float gExtentsOpacity, _p1;
    float gFootX, gFootY, gRTW, gRTH;
};

// Most cells visited per axis for one pixel; a wider span is strided.
#define MAX_SPAN 16

int Stride(int lo, int hi) { return (int)max(1u, (uint)(hi - lo + MAX_SPAN) / (uint)MAX_SPAN); }

Texture2D<uint> gBinsTex    : register(t0); // (gGraphCols, gBins * gChannels)
Texture2D<uint> gExtentsTex : register(t1); // (gExtentCols, 2 * gChannels)
Texture2D<uint> gColorTex   : register(t2); // (gGraphCols, gBins * 3) luma colour sums

struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };

VSOut VSMain(uint vid : SV_VertexID)
{
    VSOut o;
    float2 uv = float2((vid << 1) & 2, vid & 2);
    o.uv = uv;
    o.pos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    return o;
}

static const float3 kChan[3] = {
    float3(1.0, 0.10, 0.10), float3(0.10, 1.0, 0.10), float3(0.25, 0.5, 1.0)
};
static const float3 kLumaGreen = float3(0.30, 1.0, 0.45);
static const float3 kWhite     = float3(1.0, 1.0, 1.0);

float Intensity(uint count) { return saturate(1.0 - exp(-(float)count * gGain)); }

float3 ChannelColor(uint ch)
{
    if (gMode == 0) return gColorize ? kLumaGreen : kWhite;           // luminance
    return gColorize ? kChan[ch] : float3(0.85, 0.85, 0.85);          // rgb
}

float4 PSMain(VSOut i) : SV_Target
{
    float2 uv = float2(gUVOffX, gUVOffY) + i.uv * float2(gUVScaleX, gUVScaleY);
    // Width of this pixel in uv (constant over the target; taken before any
    // branch). gFoot widens it when the target is drawn more than 2x minified,
    // where the display's 2x2 filter skips the texels between its taps.
    float2 px = float2(gUVScaleX * gFootX / gRTW, gUVScaleY * gFootY / gRTH);
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0)
        return float4(0, 0, 0, 1);

    // Screen y=0 is top of the (possibly SDR-white-scaled) axis. Bin b sits at
    // fullPos * (gBins - 1) = b, i.e. it covers [b - 0.5, b + 0.5).
    float fullPos = (1.0 - uv.y) * gYAxisTop01;
    float binScale = gYAxisTop01 * (gBins - 1);
    int c0, c1, b0, b1, e0, e1;
    precise float2 xEdges = gUVOffX + PixelEdges(i.pos.x, gRTW, gFootX) * gUVScaleX;
    precise float2 yEdges = 1.0 - (gUVOffY + PixelEdges(i.pos.y, gRTH, gFootY).yx * gUVScaleY);
    CellRange(uv.x * gGraphCols, px.x * gGraphCols, xEdges * gGraphCols - 0.5, false, (int)gGraphCols, c0, c1);
    CellRange(uv.x * gExtentCols, px.x * gExtentCols, xEdges * gExtentCols - 0.5, false, (int)gExtentCols, e0, e1);
    CellRange(fullPos * (gBins - 1) + 0.5, px.y * binScale, yEdges * binScale, i.pos.y <= 0.5 * gFootY, (int)gBins, b0, b1);
    int cs = Stride(c0, c1), bs = Stride(b0, b1), es = Stride(e0, e1);

    float3 rgb = float3(0, 0, 0);
    uint chN = (gMode == 0) ? 1u : 3u;
    for (uint ch = 0; ch < chN; ++ch) {
        if (gMode == 1 && !(gChanMask & (1u << ch))) continue;
        // The fullest of the cells this pixel stands for.
        uint count = 0;
        int2 best = int2(c0, b0);
        for (int b = b0; b <= b1; b += bs)
            for (int c = c0; c <= c1; c += cs) {
                uint n = gBinsTex.Load(int3(c, ch * gBins + b, 0));
                if (n > count) { count = n; best = int2(c, b); }
            }

        float3 traceCol;
        if (gMode == 0 && gColorize) {
            // Average source colour accumulated at that cell (normalized, /1023).
            float sr = gColorTex.Load(int3(best.x, 0 * gBins + best.y, 0));
            float sg = gColorTex.Load(int3(best.x, 1 * gBins + best.y, 0));
            float sb = gColorTex.Load(int3(best.x, 2 * gBins + best.y, 0));
            float n = max((float)count, 1.0);
            traceCol = saturate(float3(sr, sg, sb) / (n * 1023.0));
        } else {
            traceCol = ChannelColor(ch);
        }
        rgb += traceCol * Intensity(count);

        if (gExtentsPoints) {
            bool onExtent = false;
            for (int e = e0; e <= e1; e += es) {
                int lo = (int)gExtentsTex.Load(int3(e, 2 * ch + 0, 0));
                int hi = (int)gExtentsTex.Load(int3(e, 2 * ch + 1, 0));
                if (lo <= hi && ((lo >= b0 && lo <= b1) || (hi >= b0 && hi <= b1))) onExtent = true;
            }
            if (onExtent) rgb += ChannelColor(ch) * 0.6 * gExtentsOpacity;
        }
    }
    return float4(rgb, 1.0);
}
