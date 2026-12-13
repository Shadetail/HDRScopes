// Live HDR display capture via DXGI Desktop Duplication (DDA).
//
// Differs from SKIV's one-shot snip in one way: the duplicator is kept alive
// across frames (a persistent acquire/copy/release loop). When the desktop has
// not changed, the last captured texture is reused, so a static screen costs
// ~nothing. DXGI_ERROR_ACCESS_LOST (mode/HDR/fullscreen change) tears down and
// rebuilds the duplicator; the very same path is reused to retarget a different
// output at runtime.
//
// On an HDR output the captured surface is scRGB FP16 (linear, Rec.709
// primaries, 1.0 = 80 nits) — exactly what the color math downstream assumes.
// An SDR output is captured as 8-bit sRGB and exposed through an *_SRGB view,
// so reads come out linear too, with SDR white at 1.0.
//
// The capture texture is always in desktop orientation: a rotated output's
// surface arrives in the panel's native orientation and is redrawn upright.
#pragma once

#include "util/Common.h"
#include <d3d11.h>
#include <dxgi1_6.h>

class CaptureSource {
public:
    bool Init(ID3D11Device* device, POINT pickPoint);
    // Retarget to whichever output contains pickPoint (runtime monitor switch).
    bool RetargetToPoint(POINT pickPoint);
    // Retarget to a specific output index across all adapters (0-based).
    bool RetargetToIndex(int outputIndex);

    // Poll once. Returns true if a usable texture is available (fresh or reused).
    // Never blocks longer than ~timeoutMs.
    bool AcquireFrame(UINT timeoutMs = 8);

    void InvalidateOutput() { ReleaseDuplicator(); }
    void Shutdown();

    ID3D11ShaderResourceView* SRV() const { return srv_.Get(); }
    UINT Width()  const { return hasFrame_ ? width_ : 0; }
    UINT Height() const { return hasFrame_ ? height_ : 0; }
    RECT DesktopRect() const { return desktopRect_; }
    std::wstring DeviceName() const { return outDesc_.DeviceName; }
    int  OutputIndex() const { return curOutputIndex_; }
    bool IsHDR() const { return isHDR_; }
    DXGI_FORMAT Format() const { return format_; }
    bool HasFrame() const { return hasFrame_; }
    // A duplicator exists for the selected output. False after a retarget to an
    // output that can't be duplicated (HasFrame is false then too), and for a
    // moment while the duplicator is rebuilt after a display change.
    bool IsLive() const { return dup_ != nullptr; }
    // Bumps each time a new desktop frame is copied (cursor-only updates don't
    // count), so callers can tell a genuinely fresh frame from a reused one.
    UINT64 FrameSerial() const { return frameSerial_; }
    // Changes even when a replacement duplicator reuses the same texture.
    UINT64 SourceSerial() const { return sourceSerial_; }

    // Enumerate outputs for the picker UI. Returns count; fills names/rects.
    struct OutputInfo { std::wstring name; RECT rect; bool hdr; int index; };
    static std::vector<OutputInfo> EnumerateOutputs();

private:
    bool SelectOutput(POINT pt, int explicitIndex, const wchar_t* deviceName = nullptr);
    bool RefreshOutput();
    bool CreateDuplicator();
    void ReleaseDuplicator();
    bool EnsureTexture(UINT w, UINT h, DXGI_FORMAT fmt, bool renderTarget);
    bool CopyFrame(ID3D11Texture2D* surface);
    // Rotated outputs only.
    bool EnsureRotatePass();
    bool EnsureStage(const D3D11_TEXTURE2D_DESC& surface);
    bool RotateStageIntoTexture(UINT surfaceW, UINT surfaceH);

    ComPtr<ID3D11Device>            device_;
    ComPtr<ID3D11DeviceContext>     context_;
    ComPtr<IDXGIOutput5>            output5_;
    ComPtr<IDXGIOutput>             output_;     // base interface for the chosen output
    ComPtr<IDXGIOutputDuplication>  dup_;
    ComPtr<ID3D11Texture2D>         tex_;        // persistent GPU copy
    ComPtr<ID3D11ShaderResourceView> srv_;
    // Rotated outputs: the surface is copied to stage_ (native orientation,
    // readable) and drawn rotated into tex_ through rtv_.
    ComPtr<ID3D11RenderTargetView>   rtv_;
    ComPtr<ID3D11Texture2D>          stage_;
    ComPtr<ID3D11ShaderResourceView> stageSRV_;
    ComPtr<ID3D11VertexShader>       rotVS_;
    ComPtr<ID3D11PixelShader>        rotPS_;
    ComPtr<ID3D11Buffer>             rotCB_;
    bool  rotateFailed_ = false;     // the rotate shaders didn't build
    DXGI_MODE_ROTATION rotation_ = DXGI_MODE_ROTATION_IDENTITY;

    DXGI_OUTPUT_DESC outDesc_ = {};
    RECT  desktopRect_ = {};
    UINT  width_ = 0, height_ = 0;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
    bool  isHDR_ = false;
    bool  hasFrame_ = false;
    bool  frameHeld_ = false;
    UINT64 frameSerial_ = 0;
    UINT64 sourceSerial_ = 0;
    int   curOutputIndex_ = -1;
    POINT requestedPoint_ = {};
    int   requestedIndex_ = -1;
    ULONGLONG lastDupAttemptMs_ = 0;
};
