// GPU reduction over the crop region: peak luminance and peak R/G/B (four
// independent per-channel maxima) plus the mean luminance, all in scRGB units
// (1.0 = 80 nits). The channel peaks are taken in the primaries asked for, and
// once more in the capture's own Rec.709.
//
// Double-buffered + non-blocking like PixelProbe: each frame dispatches the
// reduction and copies the result into one staging buffer, then maps the OTHER
// (copied earlier) without waiting. Values are a frame stale, more while the
// GPU is running behind (so for that long after the primaries change, the
// channel peaks are still in the previous ones).
#pragma once

#include "util/Common.h"
#include "util/Primaries.h"
#include <cstdint>
#include <d3d11.h>

class PeakMeter {
public:
    bool Init(ID3D11Device* device);
    // Forget the in-flight and last results (the source went away or changed).
    void Reset() { pending_[0] = pending_[1] = haveLast_ = false; }
    struct Result {
        float lum = 0.0f;                // max luminance over the crop
        float rgb[3] = { 0, 0, 0 };      // max R, G, B in the primaries asked for
        float rgb709[3] = { 0, 0, 0 };   // max R, G, B as captured (Rec.709)
        float avgLum = 0.0f;             // mean luminance of every crop pixel
    };
    bool Measure(ID3D11ShaderResourceView* srv, UINT srcW, UINT srcH,
                 int cropX, int cropY, int cropW, int cropH,
                 primaries::Space rgbPrimaries, Result& out);
    void Shutdown();

private:
    ComPtr<ID3D11Device>              device_;
    ComPtr<ID3D11DeviceContext>       context_;
    ComPtr<ID3D11ComputeShader>       cs_;
    ComPtr<ID3D11Buffer>              cb_, buf_, staging_[2];
    ComPtr<ID3D11UnorderedAccessView> uav_;
    int      writeIdx_ = 0;
    bool     pending_[2] = { false, false };
    uint64_t pendingPx_[2] = { 0, 0 };  // crop pixel count each in-flight copy summed over
    Result   last_;
    bool     haveLast_ = false;
};
