// Map both sides of a resolve pixel from SV_Position. At a footprint of one,
// neighbours start with the same integer edge, so roundoff cannot open a gap.
float2 PixelEdges(float pixel, float targetSize, float footprint)
{
    precise float2 edges = pixel + float2(-0.5, 0.5) * footprint;
    precise float2 uv = edges / targetSize;
    return float2(edges.x == targetSize ? 1.0 : uv.x, edges.y == targetSize ? 1.0 : uv.y);
}

// p uses [i, i+1) cell coordinates. In centreIndices, cell i's centre is i.
// Interior intervals are half-open. The outer edge can include its endpoint
// because there is no adjacent pixel to take a bin centred exactly there.
void CellRange(float p, float w, float2 centreIndices, bool includeUpper, int n, out int lo, out int hi)
{
    if (w <= 1.0) { lo = (int)floor(p); hi = lo; }
    else {
        lo = (int)ceil(centreIndices.x);
        hi = includeUpper ? (int)floor(centreIndices.y) : (int)ceil(centreIndices.y) - 1;
    }
    lo = clamp(lo, 0, n - 1);
    hi = clamp(hi, lo, n - 1);
}
