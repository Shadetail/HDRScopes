#include "capture/CaptureSource.h"
#include "util/ShaderCompiler.h"

namespace { struct RotCB { INT rotation, srcW, srcH, pad; }; }

// HDR outputs report this color space via IDXGIOutput6::GetDesc1.
static bool OutputIsHDR(IDXGIOutput* output) {
    ComPtr<IDXGIOutput6> o6;
    if (FAILED(output->QueryInterface(IID_PPV_ARGS(&o6)))) return false;
    DXGI_OUTPUT_DESC1 d1 = {};
    if (FAILED(o6->GetDesc1(&d1))) return false;
    return d1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
}

// The connectors in use, each with the device name of the display on it.
// DXGI only knows the name, which stands for one of the card's image sources;
// Windows decides which source feeds which connector, and can decide
// differently after a restart. Displays that duplicate one another are several
// connectors with one name. False when Windows can't say, as while the secure
// desktop (a UAC prompt) is up.
static bool ListConnectors(std::vector<CaptureSource::DisplayId>& list) {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    UINT32 numPaths = 0, numModes = 0;
    LONG r;
    do {  // (the layout can grow between the two calls)
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &numPaths, &numModes) != ERROR_SUCCESS) return false;
        paths.resize(numPaths);
        modes.resize(numModes);
        r = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &numPaths, paths.data(), &numModes, modes.data(), nullptr);
    } while (r == ERROR_INSUFFICIENT_BUFFER);
    if (r != ERROR_SUCCESS) return false;
    paths.resize(numPaths);

    for (const auto& path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source = {};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = path.sourceInfo.adapterId;
        source.header.id = path.sourceInfo.id;
        DISPLAYCONFIG_ADAPTER_NAME card = {};
        card.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME;
        card.header.size = sizeof(card);
        card.header.adapterId = path.targetInfo.adapterId;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS ||
            DisplayConfigGetDeviceInfo(&card.header) != ERROR_SUCCESS) continue;
        list.push_back({ std::wstring(card.adapterDevicePath) + L":" + std::to_wstring(path.targetInfo.id),
                         source.viewGdiDeviceName });
    }
    return true;
}

static const CaptureSource::DisplayId* FindConnector(const std::vector<CaptureSource::DisplayId>& list, const std::wstring& connector) {
    for (const auto& c : list)
        if (_wcsicmp(c.connector.c_str(), connector.c_str()) == 0) return &c;
    return nullptr;
}

static std::wstring ConnectorOf(const std::vector<CaptureSource::DisplayId>& list, const std::wstring& deviceName) {
    for (const auto& c : list)
        if (c.name == deviceName) return c.connector;
    return {};
}

std::wstring CaptureSource::CurrentName(const DisplayId& display) {
    if (display.connector.empty()) return display.name;
    std::vector<DisplayId> connectors;
    ListConnectors(connectors);
    const DisplayId* at = FindConnector(connectors, display.connector);
    return at ? at->name : std::wstring();
}

std::vector<CaptureSource::OutputInfo> CaptureSource::EnumerateOutputs() {
    std::vector<OutputInfo> result;
    std::vector<DisplayId> connectors;
    ListConnectors(connectors);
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
                info.connector = ConnectorOf(connectors, info.name);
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

void CaptureSource::Init(ID3D11Device* device) {
    device_ = device;
    device_->GetImmediateContext(&context_);
}

void CaptureSource::ClearOutput() {
    outDesc_ = {};
    desktopRect_ = {};
    isHDR_ = false;
    output_.Reset();
    output5_.Reset();
}

// By deviceName when one is given, and then that display or none: a display
// that is not attached is never replaced by another one. Without a name, the
// display containing pt, or failing that the first one attached. Returns
// whether an output that can be duplicated is selected. If the outputs can't
// be listed at all, the selection stays as it was.
bool CaptureSource::SelectOutput(const wchar_t* deviceName, POINT pt) {
    ComPtr<IDXGIFactory1> factory;
    HR_RET(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");

    ComPtr<IDXGIOutput> chosen, firstAttached;
    DXGI_OUTPUT_DESC chosenDesc = {}, firstDesc = {};

    ComPtr<IDXGIAdapter1> adapter;
    HRESULT hr;
    for (UINT a = 0; !chosen && (hr = factory->EnumAdapters1(a, &adapter)) != DXGI_ERROR_NOT_FOUND; ++a) {
        HR_RET(hr, "EnumAdapters1");
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; !chosen && (hr = adapter->EnumOutputs(o, &output)) != DXGI_ERROR_NOT_FOUND; ++o) {
            HR_RET(hr, "EnumOutputs");
            DXGI_OUTPUT_DESC desc = {};
            output->GetDesc(&desc);
            if (desc.AttachedToDesktop) {
                if (deviceName ? wcscmp(desc.DeviceName, deviceName) == 0 : PtInRect(&desc.DesktopCoordinates, pt) != FALSE) {
                    chosen = output;
                    chosenDesc = desc;
                } else if (!deviceName && !firstAttached) {
                    firstAttached = output;
                    firstDesc = desc;
                }
            }
            output.Reset();
        }
        adapter.Reset();
    }

    if (!chosen && firstAttached) {
        HDRLog("[CaptureSource] no output at the requested point; taking the first attached output.");
        chosen = firstAttached;
        chosenDesc = firstDesc;
    }
    if (!chosen) {
        // (said once, not on every retry while it stays away)
        if (output_) HDRLog("[CaptureSource] %ls is no longer attached.", outDesc_.DeviceName);
        ClearOutput();
        return false;
    }

    output_ = chosen;
    outDesc_ = chosenDesc;
    desktopRect_ = chosenDesc.DesktopCoordinates;
    isHDR_ = OutputIsHDR(chosen.Get());

    if (FAILED(chosen.As(&output5_))) {
        HDRLog("[CaptureSource] IDXGIOutput5 unavailable (need Windows 10 1803+).");
        output5_.Reset();
        return false;
    }
    HDRLog("[CaptureSource] selected output %ls  %dx%d  HDR=%d",
           outDesc_.DeviceName,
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
    rotation_ = dd.Rotation;
    rotateFailed_ = false;  // Retry a failed pass setup once on the new duplicator.
    HDRLog("[CaptureSource] duplicator created  fmt=%d  %ux%u  rotation=%d",
           (int)format_, dd.ModeDesc.Width, dd.ModeDesc.Height, (int)rotation_);
    hasFrame_ = false;
    return true;
}

void CaptureSource::ReleaseDuplicator() {
    if (dup_ && frameHeld_) { dup_->ReleaseFrame(); frameHeld_ = false; }
    dup_.Reset();
    ++sourceSerial_;
    // Without a duplicator there is no live image. Getting one back can fail
    // for as long as the display is unplugged or held by something else, and
    // the last frame must not stand in as current all that while: only a
    // timeout on a live duplicator may hand it out again.
    hasFrame_ = false;
}

// renderTarget: the texture is drawn into (rotated outputs) instead of copied to.
bool CaptureSource::EnsureTexture(UINT w, UINT h, DXGI_FORMAT fmt, bool renderTarget) {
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
    const UINT bind = D3D11_BIND_SHADER_RESOURCE | (renderTarget ? D3D11_BIND_RENDER_TARGET : 0u);
    if (tex_ && srv_ && (rtv_ || !renderTarget)) {
        D3D11_TEXTURE2D_DESC cur = {};
        tex_->GetDesc(&cur);
        if (cur.Width == w && cur.Height == h && cur.Format == texFmt && cur.BindFlags == bind) return true;
    }
    hasFrame_ = false;
    ++sourceSerial_;  // A new SRV could also reuse the old address.
    tex_.Reset();
    srv_.Reset();
    rtv_.Reset();

    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = h;
    td.ArraySize = 1; td.MipLevels = 1;
    td.SampleDesc = { 1, 0 };
    td.Format = texFmt;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = bind;
    HR_RET(device_->CreateTexture2D(&td, nullptr, &tex_), "Create persistent capture texture");

    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = viewFmt;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    HR_RET(device_->CreateShaderResourceView(tex_.Get(), &sd, &srv_), "Create capture SRV");

    if (renderTarget) {
        // Written through the surface's own format (never *_SRGB): the rotate
        // pass must store the values exactly as they were captured.
        D3D11_RENDER_TARGET_VIEW_DESC rd = {};
        rd.Format = fmt;
        rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        HR_RET(device_->CreateRenderTargetView(tex_.Get(), &rd, &rtv_), "Create capture RTV");
    }

    width_ = w; height_ = h; format_ = fmt;
    return true;
}

bool CaptureSource::EnsureRotatePass() {
    if (rotVS_ && rotPS_ && rotCB_) return true;
    if (rotateFailed_) return false;  // don't recompile every frame
    rotVS_ = shader::MakeVertex(device_.Get(), L"rotate_ps.hlsl", "VSMain");
    rotPS_ = shader::MakePixel(device_.Get(), L"rotate_ps.hlsl", "PSMain");
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = sizeof(RotCB); bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (!rotVS_ || !rotPS_ || FAILED(device_->CreateBuffer(&bd, nullptr, &rotCB_))) {
        HDRLog("[CaptureSource] rotate pass unavailable; a rotated output can't be captured.");
        rotVS_.Reset(); rotPS_.Reset(); rotCB_.Reset();
        rotateFailed_ = true;
        return false;
    }
    return true;
}

// A readable copy of the duplicated surface, as delivered (its own size and
// format): the surface itself isn't guaranteed to be bindable as a shader input.
bool CaptureSource::EnsureStage(const D3D11_TEXTURE2D_DESC& surface) {
    if (stage_ && stageSRV_) {
        D3D11_TEXTURE2D_DESC cur = {};
        stage_->GetDesc(&cur);
        if (cur.Width == surface.Width && cur.Height == surface.Height && cur.Format == surface.Format) return true;
    }
    stage_.Reset();
    stageSRV_.Reset();

    D3D11_TEXTURE2D_DESC td = {};
    td.Width = surface.Width; td.Height = surface.Height;
    td.ArraySize = 1; td.MipLevels = 1;
    td.SampleDesc = { 1, 0 };
    td.Format = surface.Format;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    HR_RET(device_->CreateTexture2D(&td, nullptr, &stage_), "Create rotation stage texture");
    HR_RET(device_->CreateShaderResourceView(stage_.Get(), nullptr, &stageSRV_), "Create rotation stage SRV");
    return true;
}

bool CaptureSource::RotateStageIntoTexture(UINT surfaceW, UINT surfaceH) {
    D3D11_MAPPED_SUBRESOURCE ms;
    if (FAILED(context_->Map(rotCB_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return false;
    RotCB* cb = (RotCB*)ms.pData;
    cb->rotation = (INT)rotation_; cb->srcW = (INT)surfaceW; cb->srcH = (INT)surfaceH; cb->pad = 0;
    context_->Unmap(rotCB_.Get(), 0);

    D3D11_VIEWPORT vp = {}; vp.Width = (float)width_; vp.Height = (float)height_; vp.MaxDepth = 1.0f;
    context_->RSSetViewports(1, &vp);
    ID3D11RenderTargetView* rtvs[] = { rtv_.Get() };
    context_->OMSetRenderTargets(1, rtvs, nullptr);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->IASetInputLayout(nullptr);
    context_->VSSetShader(rotVS_.Get(), nullptr, 0);
    context_->PSSetShader(rotPS_.Get(), nullptr, 0);
    ID3D11Buffer* cbs[] = { rotCB_.Get() };
    context_->PSSetConstantBuffers(0, 1, cbs);
    ID3D11ShaderResourceView* srvs[] = { stageSRV_.Get() };
    context_->PSSetShaderResources(0, 1, srvs);
    context_->Draw(3, 0);
    ID3D11ShaderResourceView* nSRV[] = { nullptr };
    context_->PSSetShaderResources(0, 1, nSRV);
    ID3D11RenderTargetView* nRTV[] = { nullptr };
    context_->OMSetRenderTargets(1, nRTV, nullptr);
    return true;
}

// Bring the acquired desktop surface into tex_, in desktop orientation.
bool CaptureSource::CopyFrame(ID3D11Texture2D* surface) {
    D3D11_TEXTURE2D_DESC sdesc = {};
    surface->GetDesc(&sdesc);
    const bool quarterTurn = rotation_ == DXGI_MODE_ROTATION_ROTATE90 || rotation_ == DXGI_MODE_ROTATION_ROTATE270;
    if (!quarterTurn && rotation_ != DXGI_MODE_ROTATION_ROTATE180) {
        stage_.Reset();
        stageSRV_.Reset();
        if (!EnsureTexture(sdesc.Width, sdesc.Height, sdesc.Format, false)) return false;
        context_->CopyResource(tex_.Get(), surface);
        return true;
    }
    // Rotated output: the surface is in the panel's native orientation, while
    // the desktop rectangle, regions, the probe and the picker are all in
    // desktop orientation. A quarter turn swaps width and height.
    if (!EnsureRotatePass() || !EnsureStage(sdesc)) return false;
    if (!EnsureTexture(quarterTurn ? sdesc.Height : sdesc.Width, quarterTurn ? sdesc.Width : sdesc.Height,
                       sdesc.Format, true)) return false;
    context_->CopyResource(stage_.Get(), surface);
    return RotateStageIntoTexture(sdesc.Width, sdesc.Height);
}

bool CaptureSource::AcquireFrame(UINT timeoutMs) {
    if (!dup_) {
        // Throttle re-creation attempts so a persistent failure (e.g. a
        // protected fullscreen app holding the duplicator) doesn't spin.
        ULONGLONG now = GetTickCount64();
        if (now - lastDupAttemptMs_ < 500) return false;
        lastDupAttemptMs_ = now;
        if (!SelectWanted() || !CreateDuplicator()) return false;
    }

    DXGI_OUTDUPL_FRAME_INFO info = {};
    ComPtr<IDXGIResource> res;
    HRESULT hr = dup_->AcquireNextFrame(timeoutMs, &info, &res);

    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        // No new desktop update within the timeout: reuse the last texture.
        return hasFrame_;
    }
    if (FAILED(hr)) {
        HDRLog("[CaptureSource] AcquireNextFrame hr=0x%08lx", (unsigned long)hr);
        ReleaseDuplicator();
        return false;
    }

    frameHeld_ = true;

    // LastPresentTime == 0 means only the mouse moved (no pixel update): reuse.
    // Except while there is no frame yet: the surface always holds the current
    // desktop image, and on a static desktop no pixel update may follow.
    if (info.LastPresentTime.QuadPart != 0 || !hasFrame_) {
        ComPtr<ID3D11Texture2D> srcTex;
        hasFrame_ = SUCCEEDED(res.As(&srcTex)) && CopyFrame(srcTex.Get());
        if (hasFrame_) ++frameSerial_;
    }

    hr = dup_->ReleaseFrame();
    frameHeld_ = false;
    if (FAILED(hr)) {
        HDRLog("[CaptureSource] ReleaseFrame hr=0x%08lx", (unsigned long)hr);
        ReleaseDuplicator();
    }
    return hasFrame_;
}

// Look the wanted display up, each time through a fresh factory: DXGI caches
// output descriptions per factory, so after a display change the objects held
// here still report the old HDR state and desktop rectangle. Its device name
// is looked up each time as well, from the connector. A display that is gone
// leaves nothing selected, and the next duplicator attempt looks again.
bool CaptureSource::SelectWanted() {
    std::vector<DisplayId> connectors;
    const bool listed = ListConnectors(connectors);
    bool ok;
    if (wanted_.empty()) {
        ok = SelectOutput(nullptr, requestedPoint_);
    } else if (wanted_.connector.empty()) {
        ok = SelectOutput(wanted_.name.c_str(), POINT{});
    } else {
        if (!listed) return false;  // it can't be told where it is: the selection stays as it was
        const DisplayId* at = FindConnector(connectors, wanted_.connector);
        // (no display has an empty name: nothing gets selected)
        ok = SelectOutput(at ? at->name.c_str() : L"", POINT{});
    }
    if (ok) {
        // From here on it is this display, whatever Windows calls it next.
        // (Not on a failure: output_ can be the previous selection then.)
        wanted_.name = outDesc_.DeviceName;
        if (wanted_.connector.empty()) wanted_.connector = ConnectorOf(connectors, wanted_.name);
    }
    return ok;
}

// A retarget drops the previous output's frame: if the new output can't be
// duplicated, showing nothing beats scoping a frozen image of another monitor
// under the new one's name and rectangle.
bool CaptureSource::RetargetToPoint(POINT pickPoint) {
    ReleaseDuplicator();
    ClearOutput();
    wanted_ = {};
    requestedPoint_ = pickPoint;
    if (!SelectWanted()) {
        if (!output_) HDRLog("[CaptureSource] no attached desktop output found.");
        return false;
    }
    return CreateDuplicator();
}

bool CaptureSource::RetargetTo(const DisplayId& display) {
    if (display.empty()) return RetargetToPoint(requestedPoint_);  // no display named: the automatic choice
    ReleaseDuplicator();
    ClearOutput();
    wanted_ = display;
    if (!SelectWanted()) {
        if (!output_) HDRLog("[CaptureSource] %ls (last seen as %ls) is not attached; waiting for it.",
                             wanted_.connector.c_str(), wanted_.name.c_str());
        return false;
    }
    return CreateDuplicator();
}

void CaptureSource::Shutdown() {
    ReleaseDuplicator();
    srv_.Reset();
    rtv_.Reset();
    tex_.Reset();
    stageSRV_.Reset();
    stage_.Reset();
    rotVS_.Reset(); rotPS_.Reset(); rotCB_.Reset();
    output5_.Reset();
    output_.Reset();
    context_.Reset();
    device_.Reset();
}
