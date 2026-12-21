#include "scope/WaveformScope.h"
#include "util/ShaderCompiler.h"
#include "util/PQ.h"
#include "util/Format.h"
#include "util/UiKit.h"
#include <algorithm>
#include <cmath>

namespace {
struct WaveCB {
    UINT graphCols, bins, channels, mode;
    UINT extentCols, sampleW, sampleH, useBilinear;
    INT  cropX, cropY, cropW, cropH;
    UINT srcW, srcH, lowPassRadius, blurExtents;
    UINT extentRows, separateExtents, primaries, lowPassExtents;
};
struct GraphCB {
    UINT  graphCols, bins, channels, mode;
    float gain; UINT colorize, extentsPoints, chanMask;  // colorize: 0 off, 1 on, 2 heatmap
    float uvScaleX, uvScaleY, uvOffX, uvOffY;
    float yAxisTop01; UINT extentCols; float extentsOpacity, heatStart;
    float footX, footY, rtW, rtH;
};
inline UINT DivUp(UINT a, UINT b) { return (a + b - 1) / b; }
}

bool WaveformScope::Init(ID3D11Device* dev) {
    device_ = dev;
    device_->GetImmediateContext(&context_);
    csClearExt_ = shader::MakeCompute(dev, L"waveform_cs.hlsl", "CSClearExtents");
    csHisto_    = shader::MakeCompute(dev, L"waveform_cs.hlsl", "CSHistogram");
    csExtents_  = shader::MakeCompute(dev, L"waveform_cs.hlsl", "CSExtents");
    vs_ = shader::MakeVertex(dev, L"waveform_ps.hlsl", "VSMain");
    ps_ = shader::MakePixel (dev, L"waveform_ps.hlsl", "PSMain");
    if (!csClearExt_ || !csHisto_ || !csExtents_ || !vs_ || !ps_) return false;

    auto mkCB = [&](UINT sz, ComPtr<ID3D11Buffer>& b) {
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = sz; bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        return SUCCEEDED(device_->CreateBuffer(&bd, nullptr, &b));
    };
    if (!mkCB(sizeof(WaveCB), computeCB_) || !mkCB(sizeof(GraphCB), graphCB_)) return false;

    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    device_->CreateSamplerState(&sd, &linear_);
    return true;
}

Margins WaveformScope::GetMargins(const Settings&) const {
    // A left margin (the nit labels, a few px in from the panel's edge, and
    // their ticks) and just enough on top for the 10k label to sit centered
    // on its line; the graph is flush right and bottom.
    return { 34.0f, 0.0f, 10.0f, 0.0f };
}

void WaveformScope::DimsFor(const Settings& s, int cropW, int cropH,
                            UINT& graphCols, UINT& bins, UINT& sampleW, UINT& sampleH,
                            UINT& extCols, UINT& extRows) {
    cropW = std::max(cropW, 1); cropH = std::max(cropH, 1);
    // Continuous quality: sample the source at 1/f resolution (f = 1 → per pixel).
    float f = std::clamp(s.qualityDownsample, 1.0f, 16.0f);
    sampleW = (UINT)std::max(1l, std::lround(cropW / f));
    sampleH = (UINT)std::max(1l, std::lround(cropH / f));
    bins = 1080;
    graphCols = std::min(sampleW, 3840u);
    extCols = s.waveExtentsSupersample ? (UINT)std::min(cropW, 3840) : graphCols;
    // Supersampled extents read every source row as well as every column.
    extRows = s.waveExtentsSupersample ? (UINT)cropH : sampleH;
}

bool WaveformScope::EnsureBins(UINT graphCols, UINT bins, UINT channels, UINT extCols) {
    if (binsTex_ && graphCols_ == graphCols && bins_ == bins && channels_ == channels && extCols_ == extCols)
        return true;
    binsTex_.Reset(); binsUAV_.Reset(); binsSRV_.Reset();
    extTex_.Reset(); extUAV_.Reset(); extSRV_.Reset(); extStaging_.Reset();
    colorTex_.Reset(); colorUAV_.Reset(); colorSRV_.Reset();

    auto mk = [&](UINT w, UINT h, ComPtr<ID3D11Texture2D>& t, ComPtr<ID3D11UnorderedAccessView>& u,
                  ComPtr<ID3D11ShaderResourceView>& sr) -> bool {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w; td.Height = h; td.ArraySize = 1; td.MipLevels = 1;
        td.SampleDesc = { 1, 0 }; td.Format = DXGI_FORMAT_R32_UINT;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device_->CreateTexture2D(&td, nullptr, &t))) return false;
        if (FAILED(device_->CreateUnorderedAccessView(t.Get(), nullptr, &u))) return false;
        if (FAILED(device_->CreateShaderResourceView(t.Get(), nullptr, &sr))) return false;
        return true;
    };
    if (!mk(graphCols, bins * channels, binsTex_, binsUAV_, binsSRV_)) return false;
    if (!mk(extCols, 2 * channels, extTex_, extUAV_, extSRV_)) return false;
    // Per-cell source colour sums (R,G,B stacked) for luminance colorize.
    if (!mk(graphCols, bins * 3, colorTex_, colorUAV_, colorSRV_)) return false;

    graphCols_ = graphCols; bins_ = bins; channels_ = channels; extCols_ = extCols;
    return true;
}

void WaveformScope::Compute(const ScopeInput& in, const Settings& s) {
    if (!in.srcSRV || in.cropW <= 0 || in.cropH <= 0) return;
    curMode_ = s.waveMode;
    UINT channels = (s.waveMode == 1) ? 3u : 1u;
    UINT graphCols, bins, sampleW, sampleH, extCols, extRows;
    DimsFor(s, in.cropW, in.cropH, graphCols, bins, sampleW, sampleH, extCols, extRows);
    const bool separateExtents = s.waveExtents && s.waveExtentsSupersample &&
                                 ((UINT)in.cropW > sampleW || extRows > sampleH);
    if (!EnsureBins(graphCols, bins, channels, extCols)) return;
    perColSamples_ = std::max(1.0f, (float)sampleW * (float)sampleH / (float)graphCols);

    // Low-pass radius (in source samples): the strength is the radius in graph
    // columns, scaled by the per-column footprint so wider sources get more
    // pre-filtering. Only when the user enables low-pass.
    UINT lowPassRadius = 0;
    if (s.lowPass) {
        float footprint = std::max(1.0f, (float)sampleW / (float)std::max(1u, graphCols));
        lowPassRadius = (UINT)std::lround((float)std::clamp(s.lowPassStrength, 1, 6) * footprint);
        lowPassRadius = std::min(lowPassRadius, 48u);
    }
    // Whether source blur should also affect the extents trace.
    bool blurActive = (in.rawSRV != in.srcSRV) && in.rawSRV != nullptr;
    UINT blurExtents = (!blurActive || s.blurExtents) ? 1u : 0u;

    D3D11_MAPPED_SUBRESOURCE ms;
    if (SUCCEEDED(context_->Map(computeCB_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        WaveCB* cb = (WaveCB*)ms.pData;
        cb->graphCols = graphCols; cb->bins = bins; cb->channels = channels; cb->mode = s.waveMode;
        cb->extentCols = extCols; cb->sampleW = sampleW; cb->sampleH = sampleH;
        cb->useBilinear = s.bilinearDownsample ? 1u : 0u;
        cb->cropX = in.cropX; cb->cropY = in.cropY; cb->cropW = in.cropW; cb->cropH = in.cropH;
        cb->srcW = in.srcW; cb->srcH = in.srcH; cb->lowPassRadius = lowPassRadius; cb->blurExtents = blurExtents;
        // The histogram pass leaves the extents alone when the full-resolution
        // pass takes them, and when they are not shown (nothing reads them
        // then, and they cost atomics per sample, plus a second low-pass when
        // they read the unblurred source).
        cb->extentRows = extRows; cb->separateExtents = (separateExtents || !s.waveExtents) ? 1u : 0u;
        cb->primaries = (UINT)in.rgbPrimaries; cb->lowPassExtents = s.lowPassExtents ? 1u : 0u;
        context_->Unmap(computeCB_.Get(), 0);
    }

    // Clear counts + colour sums; clear extents via shader (min=bins, max=0).
    const UINT zero[4] = { 0, 0, 0, 0 };
    context_->ClearUnorderedAccessViewUint(binsUAV_.Get(), zero);
    context_->ClearUnorderedAccessViewUint(colorUAV_.Get(), zero);

    ID3D11Buffer* cbs[] = { computeCB_.Get() };
    context_->CSSetConstantBuffers(0, 1, cbs);
    ID3D11UnorderedAccessView* uavs[] = { binsUAV_.Get(), extUAV_.Get(), colorUAV_.Get() };
    context_->CSSetUnorderedAccessViews(0, 3, uavs, nullptr);

    context_->CSSetShader(csClearExt_.Get(), nullptr, 0);
    context_->Dispatch(DivUp(extCols, 8), DivUp(channels, 8), 1);

    ID3D11ShaderResourceView* srvs[] = { in.srcSRV, in.rawSRV ? in.rawSRV : in.srcSRV };
    context_->CSSetShaderResources(0, 2, srvs);
    ID3D11SamplerState* samp[] = { linear_.Get() };
    context_->CSSetSamplers(0, 1, samp);
    context_->CSSetShader(csHisto_.Get(), nullptr, 0);
    context_->Dispatch(DivUp(sampleW, 8), DivUp(sampleH, 8), 1);

    // Sample every source column even when several share one extents column.
    if (separateExtents) {
        context_->CSSetShader(csExtents_.Get(), nullptr, 0);
        context_->Dispatch(DivUp((UINT)in.cropW, 8), DivUp(extRows, 8), 1);
    }

    ID3D11UnorderedAccessView* nUAV[] = { nullptr, nullptr, nullptr };
    context_->CSSetUnorderedAccessViews(0, 3, nUAV, nullptr);
    ID3D11ShaderResourceView* nSRV[] = { nullptr, nullptr };
    context_->CSSetShaderResources(0, 2, nSRV);

    extReadbackValid_ = false;
    if (s.waveExtents && s.waveExtentsStyle == 1) ReadbackExtents();
}

void WaveformScope::ReadbackExtents() {
    UINT rows = 2 * channels_;
    if (!extStaging_) {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = extCols_; td.Height = rows; td.ArraySize = 1; td.MipLevels = 1;
        td.SampleDesc = { 1, 0 }; td.Format = DXGI_FORMAT_R32_UINT;
        td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device_->CreateTexture2D(&td, nullptr, &extStaging_))) return;
    }
    context_->CopyResource(extStaging_.Get(), extTex_.Get());
    D3D11_MAPPED_SUBRESOURCE ms;
    if (FAILED(context_->Map(extStaging_.Get(), 0, D3D11_MAP_READ, 0, &ms))) return;
    extData_.assign((size_t)extCols_ * rows, 0);
    const uint8_t* base = (const uint8_t*)ms.pData;
    for (UINT r = 0; r < rows; ++r) {
        const uint32_t* row = (const uint32_t*)(base + (size_t)r * ms.RowPitch);
        for (UINT c = 0; c < extCols_; ++c) extData_[(size_t)r * extCols_ + c] = row[c];
    }
    context_->Unmap(extStaging_.Get(), 0);
    extReadbackValid_ = true;
}

bool WaveformScope::EnsureRT(UINT w, UINT h) {
    if (rt_ && rtW_ == w && rtH_ == h) return true;
    rt_.Reset(); rtv_.Reset(); rtSRV_.Reset();
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = h; td.ArraySize = 1; td.MipLevels = 1;
    td.SampleDesc = { 1, 0 }; td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device_->CreateTexture2D(&td, nullptr, &rt_))) return false;
    if (FAILED(device_->CreateRenderTargetView(rt_.Get(), nullptr, &rtv_))) return false;
    if (FAILED(device_->CreateShaderResourceView(rt_.Get(), nullptr, &rtSRV_))) return false;
    rtW_ = w; rtH_ = h;
    return true;
}

double WaveformScope::YAxisTop01(const ScopeFrame& f, const Settings& s) const {
    return s.sdrWhiteZoom ? std::max(pq::NitsToPos01(f.sdrWhiteNits), 1e-4) : 1.0;
}

void WaveformScope::Render(UINT outW, UINT outH, const ScopeFrame& f, const Settings& s) {
    if (!EnsureRT(outW, outH) || !binsSRV_) return;

    D3D11_MAPPED_SUBRESOURCE ms;
    if (SUCCEEDED(context_->Map(graphCB_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        GraphCB* cb = (GraphCB*)ms.pData;
        cb->graphCols = graphCols_; cb->bins = bins_; cb->channels = channels_; cb->mode = curMode_;
        // Normalize brightness so a given gain looks the same across quality levels.
        cb->gain = s.gain * (2025.0f / perColSamples_);
        // (2 = the nit-level heatmap, which only the luminance trace has)
        cb->colorize = !s.waveColorize ? 0u : (curMode_ == 0 && s.waveLumaColors == 1) ? 2u : 1u;
        cb->extentsPoints = (s.waveExtents && s.waveExtentsStyle == 0) ? 1u : 0u;
        cb->chanMask = (s.channelEnabled[0] ? 1u : 0u) | (s.channelEnabled[1] ? 2u : 0u) | (s.channelEnabled[2] ? 4u : 0u);
        cb->uvScaleX = 1.0f / f.zoom; cb->uvScaleY = 1.0f / f.zoom;
        cb->uvOffX = f.panX; cb->uvOffY = f.panY;
        cb->yAxisTop01 = (float)YAxisTop01(f, s); cb->extentCols = extCols_;
        cb->extentsOpacity = std::clamp(s.waveExtentsOpacity, 0.0f, 1.0f);
        cb->heatStart = std::clamp(s.waveHeatmapStart, 0.0f, 10000.0f);
        // Widen each cell enough for the panel-size draw to show it.
        cb->footX = ResolveFootprint((float)outW, f.graphP1.x - f.graphP0.x);
        cb->footY = ResolveFootprint((float)outH, f.graphP1.y - f.graphP0.y);
        cb->rtW = (float)outW; cb->rtH = (float)outH;
        context_->Unmap(graphCB_.Get(), 0);
    }

    const float clear[4] = { 0, 0, 0, 1 };
    context_->ClearRenderTargetView(rtv_.Get(), clear);
    D3D11_VIEWPORT vp = {}; vp.Width = (float)outW; vp.Height = (float)outH; vp.MaxDepth = 1.0f;
    context_->RSSetViewports(1, &vp);
    ID3D11RenderTargetView* rtvs[] = { rtv_.Get() };
    context_->OMSetRenderTargets(1, rtvs, nullptr);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->IASetInputLayout(nullptr);
    context_->VSSetShader(vs_.Get(), nullptr, 0);
    context_->PSSetShader(ps_.Get(), nullptr, 0);
    ID3D11Buffer* cbs[] = { graphCB_.Get() };
    context_->PSSetConstantBuffers(0, 1, cbs);
    ID3D11ShaderResourceView* srvs[] = { binsSRV_.Get(), extSRV_.Get(), colorSRV_.Get() };
    context_->PSSetShaderResources(0, 3, srvs);
    context_->Draw(3, 0);
    ID3D11ShaderResourceView* nSRV[] = { nullptr, nullptr, nullptr };
    context_->PSSetShaderResources(0, 3, nSRV);
    ID3D11RenderTargetView* nRTV[] = { nullptr };
    context_->OMSetRenderTargets(1, nRTV, nullptr);
}

// ---- axis mapping (mirrors the shader) --------------------------------------
float WaveformScope::NitsToScreenY(double nits, const ScopeFrame& f, const Settings& s) const {
    double pos01 = pq::NitsToPos01(nits);
    double yTop = YAxisTop01(f, s);
    double sampleUVy = 1.0 - pos01 / yTop;
    double screenUVy = (sampleUVy - f.panY) * f.zoom;
    return f.graphP0.y + (float)(screenUVy * (f.graphP1.y - f.graphP0.y));
}
double WaveformScope::ScreenYToNits(float y, const ScopeFrame& f, const Settings& s) const {
    double screenUVy = (double)(y - f.graphP0.y) / (double)(f.graphP1.y - f.graphP0.y);
    double sampleUVy = screenUVy / f.zoom + f.panY;
    double yTop = YAxisTop01(f, s);
    double pos01 = (1.0 - sampleUVy) * yTop;
    return pq::Pos01ToNits(std::clamp(pos01, 0.0, 1.0));
}

// (a panel that skipped its overlay this frame has no tags on screen)
const std::vector<ControlRect>* WaveformScope::PlotHandles() const {
    return refTagsFrame_ == ImGui::GetFrameCount() && !refTags_.empty() ? &refTags_ : nullptr;
}

void WaveformScope::DrawOverlay(ImDrawList* dl, const ScopeFrame& f, Settings& s) {
    const float top = f.graphP0.y, bot = f.graphP1.y;
    const float left = f.graphP0.x, right = f.graphP1.x;
    const float graphW = right - left, graphH = bot - top;
    const float u = UiScale();
    auto inRange = [&](float y) { return y >= top - 0.5f && y <= bot + 0.5f; };

    const ImVec4 gc = ImVec4(s.graticuleColor.x, s.graticuleColor.y, s.graticuleColor.z, s.graticuleOpacity);
    const ImU32 colMajor = ImGui::GetColorU32(gc);
    const ImU32 colMinor = ImGui::GetColorU32(ImVec4(gc.x, gc.y, gc.z, gc.w * 0.6f));
    const ImU32 colText  = ImGui::GetColorU32(ImVec4(0.82f, 0.82f, 0.82f, std::max(0.8f, s.graticuleOpacity)));

    // Major decade lines span the graph (clipped to it).
    const double decades[] = { 1, 10, 100, 1000, 10000 };
    dl->PushClipRect(f.graphP0, f.graphP1, true);
    for (double dec : decades) {
        float y = NitsToScreenY(dec, f, s);
        if (inRange(y)) DrawPlotLine(dl, ImVec2(left, y), ImVec2(right, y), colMajor, 1.0f);
    }
    dl->PopClipRect();

    // 10% minor ticks sit OUTSIDE the graph in the left margin, the half-decade
    // one a little longer.
    for (double dec : decades) {
        if (dec >= 10000.0) break;
        for (int m = 2; m <= 9; ++m) {
            double n = dec * m; if (n > 10000.0) break;
            float my = NitsToScreenY(n, f, s);
            if (inRange(my)) DrawPlotLine(dl, ImVec2(left - (m == 5 ? 9.0f : 5.0f) * u, my), ImVec2(left, my), colMinor, 1.0f);
        }
    }

    // Decade labels in the LEFT margin (outside the graph). The topmost ("10k")
    // is clamped so it isn't clipped off the top of the window.
    for (double dec : decades) {
        float y = NitsToScreenY(dec, f, s);
        if (!inRange(y)) continue;
        char lab[16];
        if (dec >= 1000.0) snprintf(lab, sizeof(lab), "%gk", dec / 1000.0);
        else               snprintf(lab, sizeof(lab), "%g", dec);
        ImVec2 ts = ImGui::CalcTextSize(lab);
        float ly = std::max(y - ts.y * 0.5f, top - 10.0f * u);
        dl->AddText(ImVec2(left - 12.0f * u - ts.x, ly), colText, lab);
    }
    // Axis unit, in the gutter's bottom corner (below the lowest label).
    {
        const ImVec2 ts = ImGui::CalcTextSize("nits");
        if (NitsToScreenY(1.0, f, s) < bot - ts.y * 2.0f)
            dl->AddText(ImVec2(left - 8.0f * u - ts.x, bot - ts.y - 3.0f * u), colMinor, "nits");
    }

    // Extents white envelope line (style 1).
    if (s.waveExtents && s.waveExtentsStyle == 1 && extReadbackValid_ && extCols_ > 1) {
        auto binToY = [&](double bin) -> float {
            double fullPos = bin / (double)(bins_ - 1);
            double yTop = YAxisTop01(f, s);
            // White can round into a bin centred just above the zoomed axis:
            // the resolve draws such a bin in the top row (cell_range.hlsli,
            // ENDPOINT_SLACK), so the envelope stays on the axis top with it.
            const double kEndpointSlack = 0.1;
            if (bin - 0.5 - kEndpointSlack <= yTop * (bins_ - 1)) fullPos = std::min(fullPos, yTop);
            double sampleUVy = 1.0 - fullPos / yTop;
            double screenUVy = (sampleUVy - f.panY) * f.zoom;
            return top + (float)(screenUVy * graphH);
        };
        std::vector<ImVec2> hi, lo;
        hi.reserve(extCols_); lo.reserve(extCols_);
        for (UINT c = 0; c < extCols_; ++c) {
            uint32_t mn = bins_, mx = 0;
            for (UINT ch = 0; ch < channels_; ++ch) {
                if (curMode_ == 1 && !s.channelEnabled[ch]) continue;  // like the traces
                uint32_t cmn = extData_[(size_t)(2 * ch + 0) * extCols_ + c];
                uint32_t cmx = extData_[(size_t)(2 * ch + 1) * extCols_ + c];
                if (cmn <= cmx) { mn = std::min(mn, cmn); mx = std::max(mx, cmx); }
            }
            if (mn > mx) continue; // no samples in this column
            float u = ((float)c + 0.5f) / (float)extCols_;
            float x = left + (u - f.panX) * f.zoom * graphW;
            hi.push_back(ImVec2(x, binToY(mx)));
            lo.push_back(ImVec2(x, binToY(mn)));
        }
        ImU32 envCol = IM_COL32(255, 255, 255, (int)(std::clamp(s.waveExtentsOpacity, 0.0f, 1.0f) * 230.0f));
        dl->PushClipRect(f.graphP0, f.graphP1, true);
        if (hi.size() > 1) dl->AddPolyline(hi.data(), (int)hi.size(), envCol, 0, 1.0f);
        if (lo.size() > 1) dl->AddPolyline(lo.data(), (int)lo.size(), envCol, 0, 1.0f);
        dl->PopClipRect();
    }

    // Reference lines (draggable). A line under the cursor lights up and shows
    // the resize cursor, which is what tells the user it can be grabbed.
    ImGuiIO& io = ImGui::GetIO();
    const float refAlphaF = std::clamp(s.refLineOpacity, 0.0f, 1.0f);
    bool refHot = false;  // the cursor is on (or dragging) a reference line
    int clickedRef = -1;
    bool clickedTag = false;
    float closestLine = FLT_MAX;
    refTags_.clear();
    refTagsFrame_ = ImGui::GetFrameCount();
    dl->PushClipRect(f.graphP0, f.graphP1, true);
    for (size_t i = 0; i < s.refLines.size(); ++i) {
        if (!s.refLines[i].enabled) continue;
        float y = NitsToScreenY(s.refLines[i].nits, f, s);
        if (!inRange(y)) continue;
        char lab[32]; FormatNits(s.refLines[i].nits, lab, sizeof(lab));
        const ImVec2 ts = ImGui::CalcTextSize(lab);
        const float gripW = 7.0f * u;
        const ImVec2 tp(left + 8.0f * u, std::max(top + u, y - ts.y - 5.0f * u));
        const ImVec2 a(tp.x - 5.0f * u, tp.y - 1.0f * u), b(tp.x + gripW + 5.0f * u + ts.x + 5.0f * u, tp.y + ts.y + 1.0f * u);
        refTags_.push_back({ a, b });
        const bool onTag = ImGui::IsMouseHoveringRect(a, b);
        const bool grabbed = draggingRef_ == (int)i;
        const bool hot = grabbed || (draggingRef_ < 0 && f.graphHovered && (onTag || fabsf(io.MousePos.y - y) < 5.0f * u));
        if (hot) { ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS); refHot = true; }
        const ImU32 col = IM_COL32(255, 210, 90, (int)((hot ? std::max(refAlphaF, 0.85f) : refAlphaF) * 255.0f));
        DrawPlotLine(dl, ImVec2(left, y), ImVec2(right, y), col, std::max(1.0f, s.refLineThickness) + (hot ? 1.0f : 0.0f));
        // Value tag inside the plot at the left edge, matching the graticule
        // labels' side (those live outside; keeping this inside avoids
        // overlap). Kept legible even when the line itself is set very faint.
        // A grip in front of the number marks the tag as the handle. Being a
        // control, the tag fades with the other floating controls while the
        // cursor is away (the line stays: it is part of the measurement). Its
        // number says which level the line marks, so it goes only half as
        // transparent as the plate, outline and grip.
        const float tagFade = hot ? 1.0f : std::clamp(f.controlsAlpha, 0.0f, 1.0f);
        const float tagAlpha = hot ? 1.0f : std::max(refAlphaF, 0.7f);
        const ImU32 tagCol = IM_COL32(255, 210, 90, (int)(tagAlpha * tagFade * 255.0f));
        const ImU32 numCol = IM_COL32(255, 210, 90, (int)(tagAlpha * (0.5f + 0.5f * tagFade) * 255.0f));
        if (tagFade > 0.0f) {
            dl->AddRectFilled(a, b, IM_COL32(0, 0, 0, (int)(225.0f * tagFade)), 4.0f * u);
            // Outlined like a handle even at rest; lit when it can be grabbed.
            dl->AddRect(a, b, hot ? tagCol : IM_COL32(255, 210, 90, (int)(105.0f * tagFade)), 4.0f * u);
            const float gy = floorf(tp.y + ts.y * 0.5f) + 0.5f;
            for (int k = -1; k <= 1; ++k)
                dl->AddLine(ImVec2(tp.x, gy + k * 3.0f * u), ImVec2(tp.x + gripW, gy + k * 3.0f * u), tagCol, 1.0f);
        }
        dl->AddText(ImVec2(tp.x + gripW + 5.0f * u, tp.y), numCol, lab);

        // Prefer the visible (last drawn) handle when tags overlap. Away
        // from the tags, pick the nearest line inside the grab tolerance.
        const float distance = fabsf(io.MousePos.y - y);
        if (hot && !grabbed && io.MouseClicked[0] && (onTag || (!clickedTag && distance <= closestLine))) {
            clickedRef = (int)i;
            clickedTag = onTag;
            closestLine = distance;
            dragOffsetY_ = onTag ? y - io.MousePos.y : 0.0f;
        }
    }
    dl->PopClipRect();
    if (clickedRef >= 0) draggingRef_ = clickedRef;
    if (draggingRef_ >= 0) {
        if (io.MouseDown[0] && draggingRef_ < (int)s.refLines.size())
            s.refLines[draggingRef_].nits = std::clamp(ScreenYToNits(io.MousePos.y + dragOffsetY_, f, s), 0.0, 10000.0);
        else draggingRef_ = -1;
    }

    // Nit value of the axis position under the cursor, attached to the cursor.
    // (not while on a reference line: its own tag is the value that matters)
    if (s.showCursorNits && f.graphHovered && !refHot) {
        char lab[40];
        FormatNits(std::clamp(ScreenYToNits(io.MousePos.y, f, s), 0.0, 10000.0), lab, sizeof(lab));
        strcat_s(lab, " nits");
        ImVec2 ts = ImGui::CalcTextSize(lab);
        ImVec2 tp(io.MousePos.x + 16.0f * u, io.MousePos.y - ts.y * 0.5f);
        if (tp.x + ts.x > right - 6.0f * u) tp.x = io.MousePos.x - ts.x - 14.0f * u;
        tp.y = std::clamp(tp.y, top, std::max(top, bot - ts.y));
        DrawPlotTag(dl, tp, IM_COL32(240, 240, 240, 255), lab);
    }

    // Hover probe circles.
    if (s.showHoverProbe && f.probeValid) {
        float px = left + (float)((f.probeU - f.panX) * f.zoom * graphW);
        if (px >= left - 2 && px <= right + 2) {
            dl->PushClipRect(f.graphP0, f.graphP1, true);
            float cr = f.probeRadius;
            if (curMode_ == 0) {
                double lum = 0.2126390 * f.probeRGB[0] + 0.7151686 * f.probeRGB[1] + 0.0721923 * f.probeRGB[2];
                float y = NitsToScreenY(std::min(std::max(0.0, lum) * 80.0, 10000.0), f, s);
                DrawProbeRing(dl, ImVec2(px, y), cr, IM_COL32(255, 255, 255, 255));
            } else {
                const ImU32 cc[3] = { IM_COL32(255, 80, 80, 255), IM_COL32(80, 255, 80, 255), IM_COL32(110, 150, 255, 255) };
                for (int ch = 0; ch < 3; ++ch) {
                    if (!s.channelEnabled[ch]) continue;
                    float y = NitsToScreenY(std::min(std::max(0.0f, f.probeChannels[ch]) * 80.0, 10000.0), f, s);
                    DrawProbeRing(dl, ImVec2(px, y), cr, cc[ch]);
                }
            }
            dl->PopClipRect();
        }
    }
}

void WaveformScope::DrawControls(Settings& s) {
    const float u = UiScale();
    static const char* kModes[] = { "Luminance", "RGB" };
    static const char* kModeTips[] = {
        "One trace of overall brightness (luminance) per column.",
        "Separate red, green and blue traces, overlaid; toggle channels with the "
        "chips below. Which primaries they are measured in is set under Source > "
        "RGB primaries." };
    ui::SegmentedRow("Mode", &s.waveMode, kModes, 2, kModeTips);
    UiResetRow(s.waveMode, UiDefaults().waveMode);

    if (s.waveMode == 1) {
        // DaVinci-style R G B channel toggles.
        static const char* kNames[3] = { "R", "G", "B" };
        static const ImU32 kOn[3] = { IM_COL32(230, 51, 51, 255), IM_COL32(51, 217, 51, 255), IM_COL32(77, 128, 255, 255) };
        ui::BeginRow("Channels");
        ui::AlignRowRight(ui::ChipWidth("R") + ui::ChipWidth("G") + ui::ChipWidth("B") + 12.0f * u);
        for (int i = 0; i < 3; ++i) {
            if (i > 0) ImGui::SameLine(0.0f, 6.0f * u);
            if (ui::Chip(kNames[i], s.channelEnabled[i], kOn[i])) s.channelEnabled[i] = !s.channelEnabled[i];
            UiReset(s.channelEnabled[i], true);
        }
        ui::EndRow();
    }

    ui::ToggleRow("Colorize", &s.waveColorize);
    UiResetRow(s.waveColorize, UiDefaults().waveColorize);
    UiTip(s.waveMode == 0
          ? "Draw the trace in color instead of white: the source pixels' actual "
            "colors, or a heatmap of its nit level (Colors, below)."
          : "Draw each channel's trace in its own color instead of gray.");
    if (s.waveMode == 0 && s.waveColorize) {
        ui::BeginSub();
        static const char* kColors[] = { "Source", "Heatmap" };
        static const char* kColorTips[] = {
            "Tint the trace with the source pixels' actual colors.",
            "Color the trace by its nit level, on the scale of the luminance heatmap "
            "in Lilium's HDR analysis: cyan at 100 nits, green at 203, yellow at 400, "
            "red at 1,000, magenta at 4,000 and blue at 10,000. The trace stays white "
            "up to the level under Color above, so only the highlights are in color." };
        ui::SegmentedRow("Colors", &s.waveLumaColors, kColors, 2, kColorTips);
        UiResetRow(s.waveLumaColors, UiDefaults().waveLumaColors);
        if (s.waveLumaColors == 1) {
            // A nit level, edited like a reference line's.
            ui::BeginRow("Color above");
            float start = s.waveHeatmapStart;
            const char* fmt = (start == floorf(start)) ? "%.0f nits" : "%.2f nits";
            // (typed text can be "nan", which std::clamp lets through)
            if (ui::DragField("##heatStart", &start, ImGui::GetIO().KeyShift ? 0.02f : 0.5f, 0.0f, 10000.0f,
                              "%.2f nits", ImGuiSliderFlags_Logarithmic, fmt) && std::isfinite(start))
                s.waveHeatmapStart = std::clamp(start, 0.0f, 10000.0f);
            ui::EndRow();
            UiResetRow(s.waveHeatmapStart, UiDefaults().waveHeatmapStart);
            UiTip("The trace is white up to this level and in color above it. Set it to "
                  "what counts as SDR white for what you are measuring (80, 100, 203, a "
                  "game's paper white), or to any level you want the highlights marked "
                  "from. Color starts about 1% above the level, so a white that lands a "
                  "touch over its nominal value stays white. The colors keep their nit "
                  "levels: a higher start leaves the first ones out, and below 100 nits "
                  "the cyan carries on. Drag (hold Shift for finer steps) or ctrl-click "
                  "to type.");
        }
        ui::EndSub();
    }
    ui::GainRow("Brightness", &s.gain, 0.001f, 0.5f);
    UiResetRow(s.gain, UiDefaults().gain);
    UiTip("How much each pixel hit brightens the trace (log scale). Raise it for "
          "small or dark sources, lower it for busy full-screen content.");
    ui::ToggleRow("Extents", &s.waveExtents);
    UiResetRow(s.waveExtents, UiDefaults().waveExtents);
    UiTip("Always show each column's true minimum and maximum, even where the main "
          "trace is too faint to see - as colored points or a thin envelope line.");
    if (s.waveExtents) {
        ui::BeginSub();
        static const char* kStyles[] = { "Colored points", "White envelope line" };
        ui::ComboRow("Style", &s.waveExtentsStyle, kStyles, 2);
        UiResetRow(s.waveExtentsStyle, UiDefaults().waveExtentsStyle);
        // At per-pixel quality the extents trace already samples every source
        // column, so supersampling would be a no-op — hide the toggle.
        if (!s.perPixelQuality()) {
            ui::ToggleRow("Supersample", &s.waveExtentsSupersample);
            UiResetRow(s.waveExtentsSupersample, UiDefaults().waveExtentsSupersample);
            UiTip("Read every source pixel for the extents even when Quality samples "
                  "a coarser grid, so single-pixel peaks can't slip through.");
        }
        ui::PercentRow("Opacity##ext", &s.waveExtentsOpacity);
        UiResetRow(s.waveExtentsOpacity, UiDefaults().waveExtentsOpacity);
        ui::EndSub();
    }
    ui::ToggleRow("Zoom to SDR white", &s.sdrWhiteZoom);
    UiResetRow(s.sdrWhiteZoom, UiDefaults().sdrWhiteZoom);
    UiTip("Rescale the vertical axis so its top is the current Windows SDR-white "
          "level instead of 10,000 nits - an SDR-range view of the signal.");
    ui::ToggleRow("Low-pass filter", &s.lowPass);
    UiResetRow(s.lowPass, UiDefaults().lowPass);
    UiTip("Smooth the trace across neighboring columns (Resolve-style low pass): "
          "exposure bands become easier to read, single-column spikes fade.");
    if (s.lowPass) {
        ui::BeginSub();
        // (stepped: the filter averages whole columns, so these are all the strengths there are)
        if (ui::SliderIntRow("Strength", &s.lowPassStrength, 1, 6)) s.lowPassStrength = std::clamp(s.lowPassStrength, 1, 6);
        UiResetRow(s.lowPassStrength, UiDefaults().lowPassStrength);
        UiTip("How many neighboring columns are averaged on each side of a column: "
              "1 is the lightest filter, 6 the heaviest.");
        if (s.waveExtents) {
            ui::ToggleRow("Apply to extents", &s.lowPassExtents);
            UiResetRow(s.lowPassExtents, UiDefaults().lowPassExtents);
            UiTip("Low-pass the extents too, so they follow the smoothed trace. Off = "
                  "the extents are taken before the low-pass, so a single-column peak "
                  "keeps its full height while the trace is smoothed.");
        }
        ui::EndSub();
    }

    // Reference lines: custom count, log drag (shift = finer), thickness.
    ui::Section("Reference lines");
    // One row per line: its level (an editable field), on/off, remove.
    ImGuiIO& io = ImGui::GetIO();
    const Settings& defaults = UiDefaults();
    const float rowRight = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    const float delW = ImGui::GetFrameHeight(), switchW = 30.0f * u;
    for (size_t i = 0; i < s.refLines.size(); ++i) {
        ImGui::PushID((int)i + 500);
        const RefLine defaultRef = i < defaults.refLines.size() ? defaults.refLines[i] : RefLine{};
        float v = (float)s.refLines[i].nits;
        float speed = io.KeyShift ? 0.02f : 0.5f; // hold Shift for finer control
        ImGui::SetNextItemWidth(rowRight - ImGui::GetCursorScreenPos().x - delW - switchW - 30.0f * u);
        // Whole levels read as "500 nits"; in-between ones keep two decimals.
        const char* fmt = (v == floorf(v)) ? "%.0f nits" : "%.2f nits";
        if (ui::DragField("##nits", &v, speed, 0.0f, 10000.0f, "%.2f nits", ImGuiSliderFlags_Logarithmic, fmt))
            s.refLines[i].nits = std::clamp((double)v, 0.0, 10000.0);
        UiReset(s.refLines[i].nits, defaultRef.nits);
        UiTip("The line's nit level. Drag here (hold Shift for finer steps), "
              "ctrl-click to type, or drag the line itself on the waveform.");
        ImGui::SameLine(0.0f, 16.0f * u);
        ui::Toggle("##en", &s.refLines[i].enabled);
        UiReset(s.refLines[i].enabled, defaultRef.enabled);
        UiTip("Show this reference line on the waveform.");
        ImGui::SameLine(0.0f, 14.0f * u);
        const bool remove = ui::ToolButton("##del", ui::Icon::Close, true, nullptr, false, ImVec2(delW, delW), ui::col::TextFaint);
        UiTip("Remove this reference line.");
        ImGui::PopID();
        if (remove) { s.refLines.erase(s.refLines.begin() + i); break; }
    }
    if (ui::Button("Add reference line", ImVec2(-FLT_MIN, 0.0f))) s.refLines.push_back({ 100.0, true });
    ImGui::Dummy(ImVec2(0.0f, 2.0f * u));
    ui::SliderRow("Line thickness", &s.refLineThickness, 1.0f, 6.0f, "%.1f px");
    UiResetRow(s.refLineThickness, UiDefaults().refLineThickness);
    ui::PercentRow("Line opacity", &s.refLineOpacity);
    UiResetRow(s.refLineOpacity, UiDefaults().refLineOpacity);
}

void WaveformScope::Shutdown() {
    csClearExt_.Reset(); csHisto_.Reset(); csExtents_.Reset(); computeCB_.Reset(); linear_.Reset();
    binsTex_.Reset(); binsUAV_.Reset(); binsSRV_.Reset();
    extTex_.Reset(); extUAV_.Reset(); extSRV_.Reset(); extStaging_.Reset();
    colorTex_.Reset(); colorUAV_.Reset(); colorSRV_.Reset();
    vs_.Reset(); ps_.Reset(); graphCB_.Reset();
    rt_.Reset(); rtv_.Reset(); rtSRV_.Reset();
    context_.Reset(); device_.Reset();
}
