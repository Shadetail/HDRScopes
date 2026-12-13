// Map both sides of a resolve pixel from SV_Position. At a footprint of one,
// neighbours start with the same integer edge, so roundoff cannot open a gap.
float2 PixelEdges(float pixel, float targetSize, float footprint)
{
    precise float2 edges = clamp(pixel + float2(-0.5, 0.5) * footprint, 0.0, targetSize);
    precise float2 uv = edges / targetSize;
    return float2(edges.x == targetSize ? 1.0 : uv.x, edges.y == targetSize ? 1.0 : uv.y);
}

// How far past an axis endpoint its bin may start and still be drawn by the
// outermost pixel, in bins. The endpoint is a nominal level (SDR white on the
// zoomed axis); the captured one is rounded to FP16, which moves it by up to
// 0.06 bins and can carry it over a bin boundary the nominal value sits just
// under. WaveformScope's envelope uses the same figure (kEndpointSlack).
#define ENDPOINT_SLACK 0.1

// p uses [i, i+1) cell coordinates. In centreIndices, cell i's centre is i.
// Interior intervals are half-open. On a PQ axis the visible endpoints
// themselves can round into bins whose centres lie outside the viewport.
void CellRange(float p, float w, float2 centreIndices, int n, out int lo, out int hi,
               bool first = false, bool last = false)
{
    // At unit width, centres can lie exactly on bin boundaries. Use the
    // shared edges there so independently rounded centres cannot skip a bin.
    if (w < 1.0) { lo = (int)floor(p); hi = lo; }
    else {
        lo = (int)ceil(centreIndices.x);
        hi = (int)ceil(centreIndices.y) - 1;
    }
    if (first) lo = min(lo, (int)floor(centreIndices.x + 0.5 - ENDPOINT_SLACK));
    if (last)  hi = max(hi, (int)floor(centreIndices.y + 0.5 + ENDPOINT_SLACK));
    lo = clamp(lo, 0, n - 1);
    hi = clamp(hi, lo, n - 1);
}
