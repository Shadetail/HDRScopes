// The primaries the waveform, the histogram and the readout measure R, G and
// B in. The capture is scRGB (linear, Rec.709 primaries), where a colour
// outside Rec.709 has a component below zero; an HDR10 signal is Rec.2020,
// and DaVinci Resolve's scopes show the timeline's primaries (Rec.2020 on
// most HDR timelines). Luminance is the same in all of them, and the CIE
// diagram and the vectorscope do not depend on the choice.
// Mirrors shaders/rgb_primaries.hlsli.
#pragma once

namespace primaries {

// What the shaders take (PRIMARIES_* in rgb_primaries.hlsli).
enum Space : int { Rec709 = 0, P3 = 1, Rec2020 = 2 };  // P3: D65 white (Display P3)

// Settings::rgbPrimaries: Auto, then the spaces in the order above.
constexpr int kAuto = 0, kChoices = 4;

// Auto follows the captured display: an HDR output is driven in Rec.2020, an
// SDR one in Rec.709 (its capture never leaves that gamut).
inline Space Resolve(int choice, bool hdrOutput) {
    if (choice >= 1 && choice < kChoices) return (Space)(choice - 1);
    return hdrOutput ? Rec2020 : Rec709;
}

inline const char* Name(Space s) {
    return s == Rec2020 ? "Rec.2020" : s == P3 ? "P3-D65" : "Rec.709";
}

// scRGB (Rec.709) -> the given primaries. Each row of the matrix sums to 1,
// and is applied as the channel plus its weighted differences to the other
// two, so that a neutral pixel keeps R = G = B exactly (see the shader).
// Single precision and the shader's order of operations, on purpose: where a
// channel cancels to nearly nothing (a colour on the edge of the gamut), the
// hovered pixel should read what the trace and the peaks show for it, not
// land on the other side of zero. (Bit for bit on WARP; a GPU that fuses the
// multiply-adds can still differ in the last place.)
inline void FromRec709(Space to, const float in[3], float out[3]) {
    const float r = in[0], g = in[1], b = in[2];
    if (to == Rec2020) {
        out[0] = r + 0.3292830383779f * (g - r) + 0.0433130656874f * (b - r);
        out[1] = g + 0.0690972893582f * (r - g) + 0.0113623155663f * (b - g);
        out[2] = b + 0.0163914388752f * (r - b) + 0.0880133078772f * (g - b);
    } else if (to == P3) {
        out[0] = r + 0.1775380312856f * (g - r);
        out[1] = g + 0.0331941988510f * (r - g);
        out[2] = b + 0.0170826307211f * (r - b) + 0.0723974406640f * (g - b);
    } else {
        out[0] = in[0]; out[1] = in[1]; out[2] = in[2];
    }
}

} // namespace primaries
