// Rotates a duplicated desktop surface into desktop orientation.
//
// Desktop Duplication delivers the surface in the panel's native (unrotated)
// orientation and only reports how the desktop is rotated on it. Everything
// downstream addresses the capture in desktop coordinates, so a rotated
// output's frame is redrawn upright first. Texel-exact: one Load per pixel,
// no filtering, values untouched.
cbuffer RotCB : register(b0)
{
    int gRotation;          // DXGI_MODE_ROTATION: 2 = 90, 3 = 180, 4 = 270
    int gSrcW, gSrcH, _p0;  // size of the native-orientation surface
};
Texture2D<float4> gSrc : register(t0);

struct VSOut { float4 pos : SV_Position; };
VSOut VSMain(uint vid : SV_VertexID)
{
    VSOut o;
    float2 uv = float2((vid << 1) & 2, vid & 2);
    o.pos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    return o;
}

// d = desktop pixel, s = surface texel. The forward maps are those of
// Microsoft's Desktop Duplication sample (desktop W x H):
//   90:  d = (W - s.y, s.x)      180: d = (W - s.x, H - s.y)
//   270: d = (s.y, H - s.x)
// inverted here for pixel indices.
float4 PSMain(VSOut i) : SV_Target
{
    int2 d = (int2)i.pos.xy;
    int2 s = d;
    if (gRotation == 2)      s = int2(d.y, gSrcH - 1 - d.x);
    else if (gRotation == 3) s = int2(gSrcW - 1 - d.x, gSrcH - 1 - d.y);
    else if (gRotation == 4) s = int2(gSrcW - 1 - d.y, d.x);
    return gSrc.Load(int3(s, 0));
}
