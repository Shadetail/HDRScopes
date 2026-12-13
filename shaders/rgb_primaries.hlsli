// The primaries the waveform, the histogram and the peak meter measure R, G
// and B in (Settings > Source > RGB primaries). The capture is scRGB: linear,
// Rec.709 primaries, where a colour outside Rec.709 has a component below
// zero. Luminance is the same in all of them. Mirrored on the CPU by
// src/util/Primaries.h.
#define PRIMARIES_REC709  0u
#define PRIMARIES_P3      1u   // P3 primaries, D65 white (Display P3)
#define PRIMARIES_REC2020 2u

// Each row of a conversion matrix sums to 1 (white stays white), so a row is
// applied as the channel itself plus its weighted differences to the other
// two. A neutral pixel then comes out with R = G = B exactly; the plain
// matrix product gets there only to rounding, which shows in a readout.
float3 Rec709ToPrimaries(float3 c, uint primaries)
{
    if (primaries == PRIMARIES_REC2020)
        return float3(c.r + 0.3292830383779 * (c.g - c.r) + 0.0433130656874 * (c.b - c.r),
                      c.g + 0.0690972893582 * (c.r - c.g) + 0.0113623155663 * (c.b - c.g),
                      c.b + 0.0163914388752 * (c.r - c.b) + 0.0880133078772 * (c.g - c.b));
    if (primaries == PRIMARIES_P3)
        return float3(c.r + 0.1775380312856 * (c.g - c.r),
                      c.g + 0.0331941988510 * (c.r - c.g),
                      c.b + 0.0170826307211 * (c.r - c.b) + 0.0723974406640 * (c.g - c.b));
    return c;
}
