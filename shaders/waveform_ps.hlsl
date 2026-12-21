// Waveform render-side resolve. Samples the uint bins texture, applies gain,
// colorize, channel mask, the pan/zoom transform and the SDR-white vertical
// axis scaling. Extents "points" style (0) is drawn here; the "white line"
// style is drawn CPU-side as a polyline. In luminance mode, colorize tints the
// trace by the real source colour accumulated per cell (Resolve-style), or
// colours it by its nit level (the heatmap: white up to 100 nits, so only the
// highlights are in colour).
//
// An output pixel that stands for several bins or columns (a panel smaller
// than the bin grid) shows their mean count. Every cell under the pixel
// counts, so a trace one bin thick is never skipped, and the plot is as
// bright in a small panel as in a large one. (The strongest cell alone would
// not be: the fullest of ten noisy cells is well above their average, which
// made a quad-layout waveform half again as bright as a full-window one.)

#include "cell_range.hlsli"
#include "colorspaces.hlsli"

cbuffer GraphCB : register(b0)
{
    uint  gGraphCols, gBins, gChannels, gMode;   // mode 0=luma,1=rgb
    float gGain; uint gColorize; uint gExtentsPoints; uint gChanMask;  // colorize 0=off,1=on,
                                                 // 2=heatmap (luminance mode only)
    float gUVScaleX, gUVScaleY, gUVOffX, gUVOffY;
    float gYAxisTop01; uint gExtentCols; float gExtentsOpacity, _p1;
    float gFootX, gFootY, gRTW, gRTH;
};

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

float Intensity(float count) { return saturate(1.0 - exp(-count * gGain)); }

// Bin 0 holds every value at or below zero: true black, and also the negative
// scRGB components of colours outside Rec.709, which wide-gamut content is
// full of. It fills far faster than any other bin and would draw a solid line
// along the bottom of the plot, so what it adds to a pixel is shown at a
// fraction of its brightness (linear; about a third of the display level):
// still there to read, not the brightest thing on the scope.
static const float kZeroBinLevel = 0.09;

float3 ChannelColor(uint ch)
{
    if (gMode == 0) return gColorize ? kLumaGreen : kWhite;           // luminance
    return gColorize ? kChan[ch] : float3(0.85, 0.85, 0.85);          // rgb
}

// Nits at a position on the full axis (0..1 of the 0-10,000-nit PQ scale):
// the inverse of ValueToBin in waveform_cs.hlsl.
float AxisNits(float pos01)
{
    float p = pow(saturate(pos01), PQ.rcpM);
    return 10000.0 * pow(max(p - PQ.C1, 0.0) / (PQ.C2 - PQ.C3 * p), PQ.rcpN);
}

// Heatmap colour of a nit level, on the scale of the luminance heatmap in
// Lilium's HDR analysis (its 10,000-nit one), which its waveform can take as
// well: white up to 100 nits, then cyan at 100, green at 203, yellow at 400,
// red at 1,000, magenta at 4,000 and blue at 10,000, blended linearly in nits
// from one to the next.
float3 HeatmapColor(float nits)
{
    static const float  kStop[6] = { 100.0, 203.0, 400.0, 1000.0, 4000.0, 10000.0 };
    static const float3 kStopCol[6] = {
        float3(0, 1, 1), float3(0, 1, 0), float3(1, 1, 0),
        float3(1, 0, 0), float3(1, 0, 1), float3(0, 0, 1)
    };
    if (nits <= kStop[0]) return kWhite;
    // (the lowest segment that reaches up to this level is the last to assign)
    float3 c = kStopCol[5];
    for (int k = 4; k >= 0; --k)
        if (nits <= kStop[k + 1])
            c = lerp(kStopCol[k], kStopCol[k + 1], (nits - kStop[k]) / (kStop[k + 1] - kStop[k]));
    // Pure blue has a third of the luminance of the scale's next darkest
    // colour, red, and a faint trace in it is hard to see on black. Towards
    // blue the colour is lifted with white to red's luminance (like the RGB
    // mode's blue, kChan); everything up to about 6,000 nits is as it was.
    static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);
    float y = dot(c, kLuma);
    return lerp(c, kWhite, saturate((kLuma.r - y) / (1.0 - y)));
}

float4 PSMain(VSOut i) : SV_Target
{
    float2 uv = float2(gUVOffX, gUVOffY) + i.uv * float2(gUVScaleX, gUVScaleY);
    // Width of this pixel in uv (constant over the target; taken before any
    // branch). gFoot (whole texels) widens it when the target is drawn
    // minified, where the display's 2x2 filter skips texels between its taps.
    float2 foot = float2(gFootX, gFootY);
    float2 px = float2(gUVScaleX, gUVScaleY) * foot / float2(gRTW, gRTH);
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0)
        return float4(0, 0, 0, 1);

    // Screen y=0 is top of the (possibly SDR-white-scaled) axis. Bin b sits at
    // fullPos * (gBins - 1) = b, i.e. it covers [b - 0.5, b + 0.5).
    float fullPos = (1.0 - uv.y) * gYAxisTop01;
    float binScale = gYAxisTop01 * (gBins - 1);
    int c0, c1, b0, b1, e0, e1;
    precise float2 xEdges = gUVOffX + PixelEdges(i.pos.x, gRTW, foot.x) * gUVScaleX;
    precise float2 yEdges = 1.0 - (gUVOffY + PixelEdges(i.pos.y, gRTH, foot.y).yx * gUVScaleY);
    CellRange(uv.x * gGraphCols, px.x * gGraphCols, xEdges * gGraphCols - 0.5, (int)gGraphCols, c0, c1);
    CellRange(uv.x * gExtentCols, px.x * gExtentCols, xEdges * gExtentCols - 0.5, (int)gExtentCols, e0, e1);
    CellRange(fullPos * (gBins - 1) + 0.5, px.y * binScale, yEdges * binScale, (int)gBins, b0, b1,
              i.pos.y + 0.5 * foot.y >= gRTH, i.pos.y <= 0.5 * foot.y);

    float3 rgb = float3(0, 0, 0);
    uint chN = (gMode == 0) ? 1u : 3u;
    // The heatmap colours by where this pixel is on the axis, so the colours
    // run smoothly at any zoom. Where colour starts is decided per bin, though:
    // a bin is in colour only when all of it is above 100 nits, or a signal at
    // exactly 100 (an SDR white there) would come out half white, half cyan.
    const bool heat = (gMode == 0 && gColorize == 2u);
    float3 heatCol = kWhite;
    if (heat) {
        float binFloor = (floor(fullPos * (gBins - 1) + 0.5) - 0.5) / (gBins - 1);
        if (AxisNits(binFloor) > 100.0) heatCol = HeatmapColor(AxisNits(fullPos));
    }
    for (uint ch = 0; ch < chN; ++ch) {
        if (gMode == 1 && !(gChanMask & (1u << ch))) continue;
        // The mean count of the cells this pixel stands for and, for the
        // tint, the source colour summed over them.
        const bool tint = (gMode == 0 && gColorize == 1u);
        float sum = 0.0, sumZero = 0.0;  // sumZero: the part of sum that is in bin 0
        float3 colSum = float3(0, 0, 0);
        for (int b = b0; b <= b1; ++b)
            for (int c = c0; c <= c1; ++c) {
                uint n = gBinsTex.Load(int3(c, ch * gBins + b, 0));
                sum += (float)n;
                if (b == 0) sumZero += (float)n;
                if (tint && n > 0) {  // (an empty cell has no colour to add)
                    colSum.r += (float)gColorTex.Load(int3(c, 0 * gBins + b, 0));
                    colSum.g += (float)gColorTex.Load(int3(c, 1 * gBins + b, 0));
                    colSum.b += (float)gColorTex.Load(int3(c, 2 * gBins + b, 0));
                }
            }
        float cells = (float)((b1 - b0 + 1) * (c1 - c0 + 1));
        float above = Intensity((sum - sumZero) / cells);
        float level = above + (Intensity(sum / cells) - above) * kZeroBinLevel;

        // Average source colour of the samples in those cells (normalized, /1023).
        float3 traceCol = heat ? heatCol
                        : tint ? saturate(colSum / (max(sum, 1.0) * 1023.0)) : ChannelColor(ch);
        rgb += traceCol * level;

        if (gExtentsPoints) {
            bool onExtent = false;
            for (int e = e0; e <= e1; ++e) {
                int lo = (int)gExtentsTex.Load(int3(e, 2 * ch + 0, 0));
                int hi = (int)gExtentsTex.Load(int3(e, 2 * ch + 1, 0));
                if (lo <= hi && ((lo >= b0 && lo <= b1) || (hi >= b0 && hi <= b1))) onExtent = true;
            }
            if (onExtent) rgb += (heat ? heatCol : ChannelColor(ch)) * 0.6 * gExtentsOpacity;
        }
    }
    return float4(rgb, 1.0);
}
