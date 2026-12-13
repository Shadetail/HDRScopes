// Per-channel peak (max) of the crop region: L (Rec.709 luminance), R, G, B —
// plus the SUM of luminance over the region, for the average. Note the peaks
// are four independent maxima — the brightest pixel in luminance is not
// necessarily the brightest in any single channel.
//
// R, G and B are taken twice: in the primaries of gPrimaries (the readout's
// nit figures) and in the capture's own Rec.709 (its 8-bit SDR row, which is
// sRGB code values). A peak has to be taken in the primaries it is shown in:
// the three maxima come from different pixels, so they cannot be converted
// afterwards.
//
// Output buffer, 10 uints: { L, R, G, B, fraction, wholeLo, wholeHi, R709,
// G709, B709 } (R, G, B in the chosen primaries, then as captured). The peaks
// are float bit patterns; non-negative IEEE floats compare correctly as uints,
// so InterlockedMax works. SM5 has no float atomics, so the sum is fixed point
// split over three uints: each group reduces its 64 pixels in groupshared
// memory and adds one number per group. 32 fractional bits, because the
// average is read to 0.00001 nit and a near-black frame sums to very little
// per group (16 bits lost up to 0.00002 nits per pixel, several percent there).
#include "colorspaces.hlsli"
#include "rgb_primaries.hlsli"

cbuffer PCB : register(b0)
{
    int  gCropX, gCropY, gCropW, gCropH;
    uint gSrcW, gSrcH, gPrimaries, _p1;  // primaries: PRIMARIES_*
};

Texture2D<float4>   gSource : register(t0);
RWByteAddressBuffer gPeaks  : register(u0);

groupshared uint4 sMax[64];     // L, and R, G, B in the chosen primaries
groupshared uint3 sMax709[64];  // R, G, B as captured
groupshared float sSum[64];

// A stored peak only ever grows, so a group that does not beat the value
// already there has nothing to write, and most groups do not: reading first
// spares them the atomic. (A read that is out of date is lower, never higher,
// so it can only fail to spare one.)
void StoreMax(uint offset, uint v)
{
    uint prev;
    if (v > gPeaks.Load(offset)) gPeaks.InterlockedMax(offset, v, prev);
}

[numthreads(8, 8, 1)]
void CSPeak(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex)
{
    uint4 v = uint4(0, 0, 0, 0);
    uint3 v709 = uint3(0, 0, 0);
    float lumSum = 0.0;
    if ((int)id.x < gCropW && (int)id.y < gCropH) {
        int2 p = clamp(int2(gCropX + (int)id.x, gCropY + (int)id.y),
                       int2(0, 0), int2((int)gSrcW - 1, (int)gSrcH - 1));
        float3 c = Clamp_scRGB(gSource.Load(int3(p, 0)).rgb);
        // L from the unclamped channels (negative out-of-Rec.709 components
        // included) so it matches the probe and the scopes; the per-channel
        // peaks need non-negative floats for the uint-compare InterlockedMax.
        float  lum = max(dot(c, float3(0.2126390, 0.7151686, 0.0721923)), 0.0);
        float3 cp  = max(Rec709ToPrimaries(c, gPrimaries), 0.0);
        float3 c709 = max(c, 0.0);
        // (sign bit masked: max(-0.0, 0.0) may return -0.0, whose bit pattern
        // 0x80000000 would beat every real value in the uint compare)
        v = uint4(asuint(lum), asuint(cp.r), asuint(cp.g), asuint(cp.b)) & 0x7FFFFFFFu;
        v709 = asuint(c709) & 0x7FFFFFFFu;
        lumSum = lum;  // no cap: Clamp_scRGB already bounds each value at 65504
    }
    sMax[gi] = v;
    sMax709[gi] = v709;
    sSum[gi] = lumSum;
    GroupMemoryBarrierWithGroupSync();
    [unroll]
    for (uint step = 32; step > 0; step >>= 1) {
        if (gi < step) {
            sMax[gi] = max(sMax[gi], sMax[gi + step]);
            sMax709[gi] = max(sMax709[gi], sMax709[gi + step]);
            sSum[gi] += sSum[gi + step];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (gi == 0) {
        StoreMax(0,  sMax[0].x);
        StoreMax(4,  sMax[0].y);
        StoreMax(8,  sMax[0].z);
        StoreMax(12, sMax[0].w);
        StoreMax(28, sMax709[0].x);
        StoreMax(32, sMax709[0].y);
        StoreMax(36, sMax709[0].z);
        uint prev;
        // Group sum <= 64 * 65504, so the whole part fits a uint with room for
        // the carry. Each add reports the value it found, which is all a carry
        // needs: it holds however the groups interleave.
        float s  = sSum[0];
        uint whole = (uint)s;
        uint fraction = (uint)(frac(s) * 4294967296.0);
        gPeaks.InterlockedAdd(16, fraction, prev);
        if (prev + fraction < prev) ++whole;
        if (whole) {
            gPeaks.InterlockedAdd(20, whole, prev);
            if (prev + whole < prev) gPeaks.InterlockedAdd(24, 1u);
        }
    }
}
