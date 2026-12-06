#include "capture/CaptureSource.h"

// HDR outputs report this color space via IDXGIOutput6::GetDesc1.
static bool OutputIsHDR(IDXGIOutput* output) {
    ComPtr<IDXGIOutput6> o6;
    if (FAILED(output->QueryInterface(IID_PPV_ARGS(&o6)))) return false;
    DXGI_OUTPUT_DESC1 d1 = {};
    if (FAILED(o6->GetDesc1(&d1))) return false;
    return d1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
}

std::vector<CaptureSource::OutputInfo> CaptureSource::EnumerateOutputs() {
    std::vector<OutputInfo> result;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return result;

    int globalIndex = 0;
    ComPtr<IDXGIAdapter1> adapter;
    HRESULT hr;
    for (UINT a = 0; (hr = factory->EnumAdapters1(a, &adapter)) != DXGI_ERROR_NOT_FOUND; ++a) {
        if (FAILED(hr)) return result;
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; (hr = adapter->EnumOutputs(o, &output)) != DXGI_ERROR_NOT_FOUND; ++o) {
            if (FAILED(hr)) return result;
            DXGI_OUTPUT_DESC desc = {};
            output->GetDesc(&desc);
            if (desc.AttachedToDesktop) {
                OutputInfo info;
                info.name  = desc.DeviceName;
                info.rect  = desc.DesktopCoordinates;
                info.hdr   = OutputIsHDR(output.Get());
                info.index = globalIndex;
                result.push_back(info);
            }
            ++globalIndex;
            output.Reset();
        }
        adapter.Reset();
    }
    return result;
}

bool CaptureSource::Init(ID3D11Device* device, POINT pickPoint) {
    device_ = device;
    device_->GetImmediateContext(&context_);
    if (!SelectOutput(pickPoint, -1)) return false;
    return CreateDuplicator();
}

// deviceName (when given) wins over explicitIndex, which wins over pt. A
// search by name has no fallback: it re-finds the output already selected, and
// failing leaves the selection as it was.
bool CaptureSource::SelectOutput(POINT pt, int explicitIndex, const wchar_t* deviceName) {
    if (!deviceName) {
        requestedPoint_ = pt;
        requestedIndex_ = explicitIndex;
        outDesc_ = {};
        desktopRect_ = {};
        curOutputIndex_ = -1;
        isHDR_ = false;
        output_.Reset();
        output5_.Reset();
    }
    ComPtr<IDXGIFactory1> factory;
    HR_RET(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");

    ComPtr<IDXGIOutput> chosen;
    DXGI_OUTPUT_DESC chosenDesc = {};
    int chosenIndex = -1;
    int globalIndex = 0;

    ComPtr<IDXGIAdapter1> adapter;
    HRESULT hr;
    for (UINT a = 0; (hr = factory->EnumAdapters1(a, &adapter)) != DXGI_ERROR_NOT_FOUND; ++a) {
        HR_RET(hr, "EnumAdapters1");
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; (hr = adapter->EnumOutputs(o, &output)) != DXGI_ERROR_NOT_FOUND; ++o) {
            HR_RET(hr, "EnumOutputs");
            DXGI_OUTPUT_DESC desc = {};
            output->GetDesc(&desc);
            bool match = false;
            if (deviceName) {
                match = wcscmp(desc.DeviceName, deviceName) == 0;
            } else if (explicitIndex >= 0) {
                match = (globalIndex == explicitIndex);
            } else {
                match = desc.AttachedToDesktop && PtInRect(&desc.DesktopCoordinates, pt);
            }
            if (match && desc.AttachedToDesktop) {
                chosen = output;
                chosenDesc = desc;
                chosenIndex = globalIndex;
            }
            ++globalIndex;
            output.Reset();
            if (chosen) break;
        }
        adapter.Reset();
        if (chosen) break;
    }

    if (!chosen && deviceName) return false;

    // Fallback: first attached output.
    if (!chosen) {
        HDRLog("[CaptureSource] no output matched; falling back to the first attached output.");
        globalIndex = 0;
        for (UINT a = 0; (hr = factory->EnumAdapters1(a, &adapter)) != DXGI_ERROR_NOT_FOUND; ++a) {
            HR_RET(hr, "EnumAdapters1");
            ComPtr<IDXGIOutput> output;
            for (UINT o = 0; (hr = adapter->EnumOutputs(o, &output)) != DXGI_ERROR_NOT_FOUND; ++o) {
                HR_RET(hr, "EnumOutputs");
                DXGI_OUTPUT_DESC desc = {};
                output->GetDesc(&desc);
                if (desc.AttachedToDesktop) {
                    chosen = output;
                    chosenDesc = desc;
                    chosenIndex = globalIndex;
                    break;
                }
                ++globalIndex;
                output.Reset();
            }
            if (chosen) break;
            adapter.Reset();
        }
    }
    if (!chosen) {
        HDRLog("[CaptureSource] no attached desktop output found.");
        return false;
    }

    const bool hdr = OutputIsHDR(chosen.Get());
    if (hdr != isHDR_ || !EqualRect(&desktopRect_, &chosenDesc.DesktopCoordinates))
        hasFrame_ = false;
    output_ = chosen;
    outDesc_ = chosenDesc;
    desktopRect_ = chosenDesc.DesktopCoordinates;
    curOutputIndex_ = chosenIndex;
    isHDR_ = hdr;

    if (FAILED(chosen.As(&output5_))) {
        HDRLog("[CaptureSource] IDXGIOutput5 unavailable (need Windows 10 1803+).");
        output5_.Reset();
        return false;
    }
    HDRLog("[CaptureSource] selected output %d  %dx%d  HDR=%d",
           chosenIndex,
           desktopRect_.right - desktopRect_.left,
           desktopRect_.bottom - desktopRect_.top,
           (int)isHDR_);
    return true;
}

bool CaptureSource::CreateDuplicator() {
    if (!output5_) return false;

    // The formats this app can interpret. For HDR that is scRGB float only
    // (1.0 = 80 nits, linear Rec.709), which is what the desktop is composed
    // in. DuplicateOutput1 hands a fullscreen application's back buffer over
    // as-is when its format is listed, and converts to a listed one otherwise
    // - so R10G10B10A2 must stay off the list: an HDR10 game's buffer would
    // arrive as raw PQ / Rec.2020 code values and be scoped as linear scRGB.
    DXGI_FORMAT hdrFormats[] = {
        DXGI_FORMAT_R16G16B16A16_FLOAT,
        DXGI_FORMAT_R32G32B32A32_FLOAT,
    };
    DXGI_FORMAT sdrFormats[] = {
        DXGI_FORMAT_B8G8R8A8_UNORM,
        DXGI_FORMAT_R8G8B8A8_UNORM,
    };

    HRESULT hr;
    if (isHDR_)
        hr = output5_->DuplicateOutput1(device_.Get(), 0, _countof(hdrFormats), hdrFormats, &dup_);
    else
        hr = output5_->DuplicateOutput1(device_.Get(), 0, _countof(sdrFormats), sdrFormats, &dup_);

    if (FAILED(hr)) {
        HDRLog("[CaptureSource] DuplicateOutput1 failed hr=0x%08lx", (unsigned long)hr);
        return false;
    }

    DXGI_OUTDUPL_DESC dd = {};
    dup_->GetDesc(&dd);
    format_ = dd.ModeDesc.Format;
    HDRLog("[CaptureSource] duplicator created  fmt=%d  %ux%u",
           (int)format_, dd.ModeDesc.Width, dd.ModeDesc.Height);
    hasFrame_ = false;
    return true;
}

void CaptureSource::ReleaseDuplicator() {
    if (dup_ && frameHeld_) { dup_->ReleaseFrame(); frameHeld_ = false; }
    dup_.Reset();
}

bool CaptureSource::EnsureTexture(UINT w, UINT h, DXGI_FORMAT fmt) {
    // An 8-bit desktop image is sRGB-encoded, while everything downstream
    // (scopes, peak meter, blur) reads the capture as linear scRGB. Keep the
    // copy typeless (CopyResource from the UNORM desktop surface stays legal)
    // and view it as *_SRGB, so every read linearizes: SDR white becomes 1.0,
    // i.e. the 80-nit reference. Float captures are already linear scRGB.
    DXGI_FORMAT texFmt = fmt, viewFmt = fmt;
    switch (fmt) {
    case DXGI_FORMAT_B8G8R8A8_UNORM:
        texFmt = DXGI_FORMAT_B8G8R8A8_TYPELESS; viewFmt = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB; break;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
        texFmt = DXGI_FORMAT_R8G8B8A8_TYPELESS; viewFmt = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; break;
    default: break;
    }

    // Compare against the texture's own description, not format_: a retarget
    // rewrites format_ from the new duplicator before the first frame arrives,
    // so an HDR<->SDR switch between same-resolution outputs used to keep the
    // old-format texture and every CopyResource into it silently failed.
    if (tex_ && srv_) {
        D3D11_TEXTURE2D_DESC cur = {};
        tex_->GetDesc(&cur);
        if (cur.Width == w && cur.Height == h && cur.Format == texFmt) return true;
    }
    hasFrame_ = false;
    tex_.Reset();
    srv_.Reset();

    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = h;
    td.ArraySize = 1; td.MipLevels = 1;
    td.SampleDesc = { 1, 0 };
    td.Format = texFmt;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    HR_RET(device_->CreateTexture2D(&td, nullptr, &tex_), "Create persistent capture texture");

    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = viewFmt;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    HR_RET(device_->CreateShaderResourceView(tex_.Get(), &sd, &srv_), "Create capture SRV");

    width_ = w; height_ = h; format_ = fmt;
    return true;
}

bool CaptureSource::AcquireFrame(UINT timeoutMs) {
    if (!dup_) {
        // Throttle re-creation attempts so a persistent failure (e.g. a
        // protected fullscreen app holding the duplicator) doesn't spin.
        ULONGLONG now = GetTickCount64();
        if (now - lastDupAttemptMs_ < 500) return hasFrame_;
        lastDupAttemptMs_ = now;
        if (!RefreshOutput() || !CreateDuplicator()) return hasFrame_;
    }

    DXGI_OUTDUPL_FRAME_INFO info = {};
    ComPtr<IDXGIResource> res;
    HRESULT hr = dup_->AcquireNextFrame(timeoutMs, &info, &res);

    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        // No new desktop update within the timeout: reuse the last texture.
        return hasFrame_;
    }
    if (hr == DXGI_ERROR_ACCESS_LOST) {
        HDRLog("[CaptureSource] ACCESS_LOST; rebuilding duplicator.");
        ReleaseDuplicator();
        // A mode change may have toggled HDR or moved/resized the output.
        lastDupAttemptMs_ = GetTickCount64();
        if (RefreshOutput()) CreateDuplicator();
        return hasFrame_;
    }
    if (FAILED(hr)) {
        HDRLog("[CaptureSource] AcquireNextFrame hr=0x%08lx", (unsigned long)hr);
        return hasFrame_;
    }

    frameHeld_ = true;

    // LastPresentTime == 0 means only the mouse moved (no pixel update): reuse.
    // Except while there is no frame yet: the surface always holds the current
    // desktop image, and on a static desktop no pixel update may follow.
    if (info.LastPresentTime.QuadPart != 0 || !hasFrame_) {
        ComPtr<ID3D11Texture2D> srcTex;
        if (SUCCEEDED(res.As(&srcTex))) {
            D3D11_TEXTURE2D_DESC sdesc = {};
            srcTex->GetDesc(&sdesc);
            if (EnsureTexture(sdesc.Width, sdesc.Height, sdesc.Format)) {
                context_->CopyResource(tex_.Get(), srcTex.Get());
                hasFrame_ = true;
                ++frameSerial_;
            }
        }
    }

    hr = dup_->ReleaseFrame();
    frameHeld_ = false;
    if (hr == DXGI_ERROR_ACCESS_LOST) ReleaseDuplicator();
    return hasFrame_;
}

// Re-resolve the selected output through a fresh factory. DXGI caches output
// descriptions per factory, so after a display change the objects held here
// still report the old HDR state and desktop rectangle. No-op when the output
// can't be found (unplugged): the next duplicator attempt tries again.
bool CaptureSource::RefreshOutput() {
    if (!outDesc_.DeviceName[0]) return SelectOutput(requestedPoint_, requestedIndex_);
    const std::wstring name = outDesc_.DeviceName;
    return SelectOutput(POINT{0, 0}, -1, name.c_str());
}

// A retarget drops the previous output's frame: if the new output can't be
// duplicated, showing nothing beats scoping a frozen image of another monitor
// under the new one's name and rectangle.
bool CaptureSource::RetargetToPoint(POINT pickPoint) {
    ReleaseDuplicator();
    hasFrame_ = false;
    if (!SelectOutput(pickPoint, -1)) return false;
    return CreateDuplicator();
}

bool CaptureSource::RetargetToIndex(int outputIndex) {
    ReleaseDuplicator();
    hasFrame_ = false;
    if (!SelectOutput(POINT{0, 0}, outputIndex)) return false;
    return CreateDuplicator();
}

void CaptureSource::Shutdown() {
    ReleaseDuplicator();
    srv_.Reset();
    tex_.Reset();
    output5_.Reset();
    output_.Reset();
    context_.Reset();
    device_.Reset();
}
