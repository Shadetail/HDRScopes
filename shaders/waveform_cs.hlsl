// Waveform compute: clear -> histogram (counts at graphCols) + per-column
// min/max extents (at a possibly higher extentCols, for supersampled extents).
// Source is sampled on an arbitrary grid (sampleW x sampleH); bilinear filtering
// averages neighbourhoods to suppress the noise patterns nearest sampling leaves.
//
// Low-pass: a Resolve-style pre-plot filter that averages the source-derived
// signal horizontally (along source X, per scanline) BEFORE binning, so the
// trace gets cleaner without the rendered scope being smeared.
//
// The extents choose their signal separately: which source they read (the
// blurred one or the original, gBlurExtents) and whether it is low-passed
// (gLowPassExtents), so they can keep the true minimum and maximum of a
// column while the trace is smoothed.
//
// Vertical axis: scRGB -> 0..1 via LinearToPQ(value, 125); 125 scRGB = 10,000 nits.
// RGB mode plots the channels in the primaries of gPrimaries; luminance, and
// the colours the luminance trace is tinted with, stay scRGB.
#include "colorspaces.hlsli"
#include "rgb_primaries.hlsli"

#define MAX_PQ_SCRGB 125.0

cbuffer WaveformCB : register(b0)
{
    uint gGraphCols, gBins, gChannels, gMode;          // mode 0=luma,1=rgb
    uint gExtentCols, gSampleW, gSampleH, gUseBilinear;
    int  gCropX, gCropY, gCropW, gCropH;
    uint gSrcW, gSrcH, gLowPassRadius, gBlurExtents;   // lowpass radius (samples); blur->extents flag
    uint gExtentRows, gSeparateExtents, gPrimaries, gLowPassExtents;  // primaries: PRIMARIES_* (RGB mode);
                                                       // low-pass -> extents flag
};

Texture2D<float4> gSource    : register(t0); // possibly source-blurred (counts)
Texture2D<float4> gSourceRaw : register(t1); // unblurred original (extents)
SamplerState      gLinear    : register(s0);
RWTexture2D<uint> gBinsRW    : register(u0); // (gGraphCols, gBins * gChannels)
RWTexture2D<uint> gExtentsRW : register(u1); // (gExtentCols, 2 * gChannels)
RWTexture2D<uint> gColorRW   : register(u2); // (gGraphCols, gBins * 3) luma colour sums

float ScrgbLuminance(float3 c)
{
    return dot(c, float3(0.2126390039920806884765625,
                         0.715168654918670654296875,
                         0.072192318737506866455078125));
}

int ValueToBin(float scrgbValue)
{
    float x = pow(max(scrgbValue, 0.0) / MAX_PQ_SCRGB, PQ.N);
    float nd = (PQ.C1 + PQ.C2 * x) / (1.0 + PQ.C3 * x);
    float pos01 = pow(nd, PQ.M);
    int bin = (int)(pos01 * (gBins - 1) + 0.5);
    return clamp(bin, 0, (int)gBins - 1);
}

// Sample the source at sample-space (u,v), honouring the bilinear/nearest mode.
// Positions are kept inside the crop region: the low-pass taps of the edge
// columns reach past it, and must not pull in pixels from outside.
float3 SampleAt(Texture2D<float4> tex, float u, float v)
{
    float3 c;
    float2 crop0 = float2(gCropX, gCropY), cropSize = float2(gCropW, gCropH);
    if (gUseBilinear) {
        float2 t = clamp(crop0 + float2(u, v) * cropSize, crop0 + 0.5, crop0 + cropSize - 0.5);
        c = tex.SampleLevel(gLinear, t / float2(gSrcW, gSrcH), 0).rgb;
    } else {
        int2 o = clamp((int2)floor(float2(u, v) * cropSize), int2(0, 0), int2(gCropW - 1, gCropH - 1));
        int2 src = clamp(int2(gCropX, gCropY) + o, int2(0, 0), int2(gSrcW - 1, gSrcH - 1));
        c = tex.Load(int3(src, 0)).rgb;
    }
    return c;
}

// The low-pass: a box average along source X around a sample already taken.
float3 LowPass(Texture2D<float4> tex, float3 center, float u, float v)
{
    float3 acc = center; float wsum = 1.0;
    for (uint k = 1; k <= gLowPassRadius; ++k) {
        float du = (float)k / gSampleW;
        acc += SampleAt(tex, u - du, v);
        acc += SampleAt(tex, u + du, v);
        wsum += 2.0;
    }
    return acc / wsum;
}

// The (sanitized) pixel an extent is taken from at (u,v).
float3 ExtentSignal(float u, float v)
{
    const bool lowPass = gLowPassExtents != 0u && gLowPassRadius > 0u;
    float3 e;
    if (gBlurExtents != 0u) {
        e = SampleAt(gSource, u, v);
        if (lowPass) e = LowPass(gSource, e, u, v);
    } else {
        e = SampleAt(gSourceRaw, u, v);
        if (lowPass) e = LowPass(gSourceRaw, e, u, v);
    }
    return Clamp_scRGB(e);
}

[numthreads(8, 8, 1)]
void CSClearExtents(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= gExtentCols || id.y >= gChannels) return;
    gExtentsRW[uint2(id.x, 2 * id.y + 0)] = gBins; // min starts high
    gExtentsRW[uint2(id.x, 2 * id.y + 1)] = 0;     // max starts low
}

void AddCount(uint col, uint ch, int bin) { InterlockedAdd(gBinsRW[uint2(col, ch * gBins + (uint)bin)], 1u); }
void AddExtent(uint extCol, uint ch, int bin)
{
    InterlockedMin(gExtentsRW[uint2(extCol, 2 * ch + 0)], (uint)bin);
    InterlockedMax(gExtentsRW[uint2(extCol, 2 * ch + 1)], (uint)bin);
}
// A (sanitized) pixel's extents: its luminance, or its three channels in the
// chosen primaries.
void AddExtents(uint extCol, float3 c)
{
    if (gMode == 0) {
        AddExtent(extCol, 0, ValueToBin(ScrgbLuminance(c)));
    } else {
        float3 p = Rec709ToPrimaries(c, gPrimaries);
        AddExtent(extCol, 0, ValueToBin(p.r));
        AddExtent(extCol, 1, ValueToBin(p.g));
        AddExtent(extCol, 2, ValueToBin(p.b));
    }
}

// Supersampled extents run one thread per source pixel. Several source
// columns can contribute to one extents column on outputs wider than 3840.
[numthreads(8, 8, 1)]
void CSExtents(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)gCropW || id.y >= gExtentRows) return;

    float u = (id.x + 0.5) / gCropW;
    float v = (id.y + 0.5) / gExtentRows;
    uint extCol = min((uint)(u * gExtentCols), gExtentCols - 1);

    AddExtents(extCol, ExtentSignal(u, v));
}

[numthreads(8, 8, 1)]
void CSHistogram(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= gSampleW || id.y >= gSampleH) return;

    float u = (id.x + 0.5) / gSampleW;
    float v = (id.y + 0.5) / gSampleH;

    // Counts/density source — optionally horizontally low-passed along source X.
    float3 center = SampleAt(gSource, u, v);
    float3 c = center;
    if (gLowPassRadius > 0u) c = LowPass(gSource, center, u, v);
    c = Clamp_scRGB(c);

    uint col    = min((uint)(u * gGraphCols),  gGraphCols - 1);

    if (gMode == 0) {
        int bin = ValueToBin(ScrgbLuminance(c));
        AddCount(col, 0, bin);
        // Accumulate the source pixel's normalized colour at this cell so the
        // luma trace can be tinted by the real image colour (Resolve-style).
        float mx = max(c.r, max(c.g, c.b));
        float3 norm = (mx > 1e-5) ? saturate(c / mx) : float3(1, 1, 1);
        uint3 q = (uint3)(norm * 1023.0 + 0.5);
        InterlockedAdd(gColorRW[uint2(col, 0u * gBins + (uint)bin)], q.r);
        InterlockedAdd(gColorRW[uint2(col, 1u * gBins + (uint)bin)], q.g);
        InterlockedAdd(gColorRW[uint2(col, 2u * gBins + (uint)bin)], q.b);
    } else {
        float3 p = Rec709ToPrimaries(c, gPrimaries);
        AddCount(col, 0, ValueToBin(p.r));
        AddCount(col, 1, ValueToBin(p.g));
        AddCount(col, 2, ValueToBin(p.b));
    }

    // A coarse, interpolated sample can belong to a different source
    // column. Only the full-resolution pass may update extents in that case.
    // (Also set when the extents are not shown: nothing reads them then.)
    if (gSeparateExtents) return;
    uint extCol = min((uint)(u * gExtentCols), gExtentCols - 1);
    // Reading the same source as the counts, the extents reuse their taps:
    // the filtered value, or the centre one when they are not low-passed.
    float3 cExt;
    if (gBlurExtents != 0u) cExt = (gLowPassExtents != 0u) ? c : Clamp_scRGB(center);
    else cExt = ExtentSignal(u, v);
    AddExtents(extCol, cExt);
}
