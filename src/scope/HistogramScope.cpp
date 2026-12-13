#include "scope/HistogramScope.h"
#include "util/ShaderCompiler.h"
#include "util/PQ.h"
#include "util/Format.h"
#include "util/UiKit.h"
#include <algorithm>
#include <cmath>

namespace {
struct HCB { UINT bins, sampleW, sampleH, useBilinear; INT cropX, cropY, cropW, cropH; UINT srcW, srcH, primaries, p1; };
struct GCB { UINT bins, mode, chanMask, colorize; float gain, uvScaleX, uvOffX, xAxisTop01;
             float footX, rtW, p1, p2; };
inline UINT DivUp(UINT a, UINT b) { return (a + b - 1) / b; }
void SampleDims(const Settings& s, int cw, int ch, UINT& sw, UINT& sh) {
    float f = std::clamp(s.qualityDownsample, 1.0f, 16.0f);
    sw = (UINT)std::max(1l, std::lround(cw / f));
    sh = (UINT)std::max(1l, std::lround(ch / f));
}
}

bool HistogramScope::Init(ID3D11Device* dev) {
    device_ = dev; device_->GetImmediateContext(&context_);
    cs_ = shader::MakeCompute(dev, L"histogram_cs.hlsl", "CSHistogram");
    vs_ = shader::MakeVertex(dev, L"histogram_ps.hlsl", "VSMain");
    ps_ = shader::MakePixel (dev, L"histogram_ps.hlsl", "PSMain");
    if (!cs_ || !vs_ || !ps_) return false;
    auto mkCB = [&](UINT sz, ComPtr<ID3D11Buffer>& b) {
        D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = sz; bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        return SUCCEEDED(device_->CreateBuffer(&bd, nullptr, &b));
    };
    if (!mkCB(sizeof(HCB), computeCB_) || !mkCB(sizeof(GCB), graphCB_)) return false;
    D3D11_SAMPLER_DESC sd = {}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    device_->CreateSamplerState(&sd, &linear_);

    D3D11_TEXTURE2D_DESC td = {};
    td.Width = bins_; td.Height = 4; td.ArraySize = 1; td.MipLevels = 1; td.SampleDesc = { 1, 0 };
    td.Format = DXGI_FORMAT_R32_UINT; td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device_->CreateTexture2D(&td, nullptr, &histTex_))) return false;
    if (FAILED(device_->CreateUnorderedAccessView(histTex_.Get(), nullptr, &histUAV_))) return false;
    if (FAILED(device_->CreateShaderResourceView(histTex_.Get(), nullptr, &histSRV_))) return false;
    return true;
}

void HistogramScope::Compute(const ScopeInput& in, const Settings& s) {
    if (!in.srcSRV || in.cropW <= 0 || in.cropH <= 0) return;
    UINT sw, sh; SampleDims(s, in.cropW, in.cropH, sw, sh);
    totalSamples_ = std::max(1.0f, (float)sw * (float)sh);
    D3D11_MAPPED_SUBRESOURCE ms;
    if (SUCCEEDED(context_->Map(computeCB_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        HCB* cb = (HCB*)ms.pData;
        cb->bins = bins_; cb->sampleW = sw; cb->sampleH = sh; cb->useBilinear = s.bilinearDownsample ? 1u : 0u;
        cb->cropX = in.cropX; cb->cropY = in.cropY; cb->cropW = in.cropW; cb->cropH = in.cropH;
        cb->srcW = in.srcW; cb->srcH = in.srcH; cb->primaries = (UINT)in.rgbPrimaries; cb->p1 = 0;
        context_->Unmap(computeCB_.Get(), 0);
    }
    const UINT zero[4] = { 0, 0, 0, 0 };
    context_->ClearUnorderedAccessViewUint(histUAV_.Get(), zero);
    ID3D11Buffer* cbs[] = { computeCB_.Get() }; context_->CSSetConstantBuffers(0, 1, cbs);
    ID3D11UnorderedAccessView* uavs[] = { histUAV_.Get() }; context_->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
    ID3D11ShaderResourceView* srvs[] = { in.srcSRV }; context_->CSSetShaderResources(0, 1, srvs);
    ID3D11SamplerState* samp[] = { linear_.Get() }; context_->CSSetSamplers(0, 1, samp);
    context_->CSSetShader(cs_.Get(), nullptr, 0);
    context_->Dispatch(DivUp(sw, 8), DivUp(sh, 8), 1);
    ID3D11UnorderedAccessView* n[] = { nullptr }; context_->CSSetUnorderedAccessViews(0, 1, n, nullptr);
    ID3D11ShaderResourceView* ns[] = { nullptr }; context_->CSSetShaderResources(0, 1, ns);
}

bool HistogramScope::EnsureRT(UINT w, UINT h) {
    if (rt_ && rtW_ == w && rtH_ == h) return true;
    rt_.Reset(); rtv_.Reset(); rtSRV_.Reset();
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = h; td.ArraySize = 1; td.MipLevels = 1; td.SampleDesc = { 1, 0 };
    td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device_->CreateTexture2D(&td, nullptr, &rt_))) return false;
    if (FAILED(device_->CreateRenderTargetView(rt_.Get(), nullptr, &rtv_))) return false;
    if (FAILED(device_->CreateShaderResourceView(rt_.Get(), nullptr, &rtSRV_))) return false;
    rtW_ = w; rtH_ = h; return true;
}

void HistogramScope::Render(UINT outW, UINT outH, const ScopeFrame& f, const Settings& s) {
    if (!EnsureRT(outW, outH)) return;
    D3D11_MAPPED_SUBRESOURCE ms;
    if (SUCCEEDED(context_->Map(graphCB_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        GCB* cb = (GCB*)ms.pData;
        cb->bins = bins_; cb->mode = (UINT)s.histoMode;
        cb->chanMask = (s.histoChannelEnabled[0] ? 1u : 0u) | (s.histoChannelEnabled[1] ? 2u : 0u) | (s.histoChannelEnabled[2] ? 4u : 0u);
        cb->colorize = s.histoColorize ? 1u : 0u;
        cb->gain = s.histoGain * (2073600.0f / totalSamples_);
        cb->uvScaleX = 1.0f / f.zoom; cb->uvOffX = f.panX;
        cb->xAxisTop01 = (float)XAxisTop01(f, s);
        // The target is drawn at panel size through a 2x2 filter. At r target
        // pixels per panel pixel that skips r - 2 columns between taps, so
        // above 2x a bin must show in r - 1 neighboring pixels to be sure of
        // landing on a tap.
        cb->footX = ResolveFootprint((float)outW, f.graphP1.x - f.graphP0.x);
        cb->rtW = (float)outW; cb->p1 = cb->p2 = 0;
        context_->Unmap(graphCB_.Get(), 0);
    }
    const float clear[4] = { 0, 0, 0, 1 };
    context_->ClearRenderTargetView(rtv_.Get(), clear);
    D3D11_VIEWPORT vp = {}; vp.Width = (float)outW; vp.Height = (float)outH; vp.MaxDepth = 1;
    context_->RSSetViewports(1, &vp);
    ID3D11RenderTargetView* rtvs[] = { rtv_.Get() }; context_->OMSetRenderTargets(1, rtvs, nullptr);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->IASetInputLayout(nullptr);
    context_->VSSetShader(vs_.Get(), nullptr, 0); context_->PSSetShader(ps_.Get(), nullptr, 0);
    ID3D11Buffer* cbs[] = { graphCB_.Get() }; context_->PSSetConstantBuffers(0, 1, cbs);
    ID3D11ShaderResourceView* srvs[] = { histSRV_.Get() }; context_->PSSetShaderResources(0, 1, srvs);
    context_->Draw(3, 0);
    ID3D11ShaderResourceView* n[] = { nullptr }; context_->PSSetShaderResources(0, 1, n);
    ID3D11RenderTargetView* nr[] = { nullptr }; context_->OMSetRenderTargets(1, nr, nullptr);
}

double HistogramScope::XAxisTop01(const ScopeFrame& f, const Settings& s) const {
    return s.histoSdrWhiteZoom ? std::max(pq::NitsToPos01(f.sdrWhiteNits), 1e-4) : 1.0;
}
float HistogramScope::NitsToScreenX(double nits, const ScopeFrame& f, const Settings& s) const {
    double pos01 = pq::NitsToPos01(nits) / XAxisTop01(f, s);
    double screenUVx = (pos01 - f.panX) * f.zoom;
    return f.graphP0.x + (float)(screenUVx * (f.graphP1.x - f.graphP0.x));
}
double HistogramScope::ScreenXToNits(float x, const ScopeFrame& f, const Settings& s) const {
    double screenUVx = (double)(x - f.graphP0.x) / (double)(f.graphP1.x - f.graphP0.x);
    double pos01 = (screenUVx / f.zoom + f.panX) * XAxisTop01(f, s);
    return pq::Pos01ToNits(std::clamp(pos01, 0.0, 1.0));
}

void HistogramScope::DrawOverlay(ImDrawList* dl, const ScopeFrame& f, Settings& s) {
    const float top = f.graphP0.y, bot = f.graphP1.y, left = f.graphP0.x, right = f.graphP1.x;
    const float u = UiScale();
    const ImVec4 gc(s.graticuleColor.x, s.graticuleColor.y, s.graticuleColor.z, s.graticuleOpacity);
    const ImU32 colMajor = ImGui::GetColorU32(gc);
    const ImU32 colText = ImGui::GetColorU32(ImVec4(0.82f, 0.82f, 0.82f, std::max(0.8f, s.graticuleOpacity)));
    auto inX = [&](float x) { return x >= left - 0.5f && x <= right + 0.5f; };

    dl->PushClipRect(f.graphP0, f.graphP1, true);
    const double decades[] = { 1, 10, 100, 1000, 10000 };
    for (double dec : decades) {
        float x = NitsToScreenX(dec, f, s);
        // Lighter than the axis ticks: these cross the filled rows.
        if (inX(x)) DrawPlotLine(dl, ImVec2(x, top), ImVec2(x, bot), ImGui::GetColorU32(ImVec4(gc.x, gc.y, gc.z, gc.w * 0.6f)), 1.0f);
    }
    dl->PopClipRect();
    // Minor ticks hang below the axis, in the label margin, so they read as
    // one continuous scale instead of showing only where no data covers them.
    const ImU32 colMinor = ImGui::GetColorU32(ImVec4(gc.x, gc.y, gc.z, gc.w * 0.6f));
    for (double dec : decades) {
        float x = NitsToScreenX(dec, f, s);
        if (inX(x)) DrawPlotLine(dl, ImVec2(x, bot), ImVec2(x, bot + 6.0f * u), colMajor, 1.0f);
        if (dec >= 10000.0) break;
        for (int m = 2; m <= 9; ++m) {
            float mx = NitsToScreenX(dec * m, f, s);
            if (inX(mx)) DrawPlotLine(dl, ImVec2(mx, bot), ImVec2(mx, bot + (m == 5 ? 5.0f : 3.0f) * u), colMinor, 1.0f);
        }
    }
    for (double dec : decades) {
        float x = NitsToScreenX(dec, f, s); if (!inX(x)) continue;
        char lab[16];
        if (dec >= 1000.0) snprintf(lab, sizeof(lab), "%gk", dec / 1000.0); else snprintf(lab, sizeof(lab), "%g", dec);
        ImVec2 ts = ImGui::CalcTextSize(lab);
        // Centered on its line, but inside the panel: the right margin is
        // narrower than half of "10k".
        const float lx = std::min(x - ts.x * 0.5f, right + (kMarginR - 2.0f) * u - ts.x);
        dl->AddText(ImVec2(lx, bot + 8.0f * u), colText, lab);
    }
    // Axis unit, at the start of the label row (it fills the gutter's width).
    {
        const ImVec2 ts = ImGui::CalcTextSize("nits");
        dl->AddText(ImVec2(left - 3.0f * u - ts.x, bot + 8.0f * u), ImGui::GetColorU32(ImVec4(0.82f, 0.82f, 0.82f, gc.w * 0.6f)), "nits");
    }

    // Row labels centred in the left gutter (the rows are told apart by more
    // than their fill color).
    if (s.histoMode != 1) {
        static const char* kRows[4] = { "L", "R", "G", "B" };
        const ImU32 kRowCols[4] = { colText, IM_COL32(255, 120, 120, 235), IM_COL32(120, 245, 120, 235), IM_COL32(140, 175, 255, 235) };
        const int rows = s.histoMode == 0 ? 4 : 1;
        for (int i = 0; i < rows; ++i) {
            const ImVec2 ts = ImGui::CalcTextSize(kRows[i]);
            const float cy = top + (bot - top) * ((float)i + 0.5f) / (float)rows;
            dl->AddText(ImVec2(floorf(left - (kGutter * u + ts.x) * 0.5f), cy - ts.y * 0.5f), kRowCols[i], kRows[i]);
        }
    }

    // Nit value of the axis position under the cursor, attached to the cursor.
    ImGuiIO& io = ImGui::GetIO();
    if (s.showCursorNits && f.graphHovered) {
        char lab[40];
        FormatNits(std::clamp(ScreenXToNits(io.MousePos.x, f, s), 0.0, 10000.0), lab, sizeof(lab));
        strcat_s(lab, " nits");
        ImVec2 ts = ImGui::CalcTextSize(lab);
        ImVec2 tp(io.MousePos.x + 16.0f * u, io.MousePos.y - ts.y * 0.5f);
        if (tp.x + ts.x > right - 6.0f * u) tp.x = io.MousePos.x - ts.x - 14.0f * u;
        tp.y = std::clamp(tp.y, top, std::max(top, bot - ts.y));
        DrawPlotTag(dl, tp, IM_COL32(240, 240, 240, 255), lab);
    }

    // Hover probe: vertical markers at the hovered pixel's nit value(s). In
    // the stacked LRGB view each marker stays in its own row (luminance in
    // the L row); the overlay view draws the three channels across the band.
    if (s.showHoverProbe && f.probeValid) {
        dl->PushClipRect(f.graphP0, f.graphP1, true);
        const double lum = 0.2126390 * f.probeRGB[0] + 0.7151686 * f.probeRGB[1] + 0.0721923 * f.probeRGB[2];
        const ImU32 cc[4] = { IM_COL32(255, 255, 255, 220), IM_COL32(255, 80, 80, 230), IM_COL32(80, 255, 80, 230), IM_COL32(110, 150, 255, 230) };
        const double nits[4] = { std::max(0.0, lum) * 80.0, std::max(0.0f, f.probeChannels[0]) * 80.0,
                                 std::max(0.0f, f.probeChannels[1]) * 80.0, std::max(0.0f, f.probeChannels[2]) * 80.0 };
        auto mark = [&](int k, float y0, float y1) {
            float x = NitsToScreenX(std::min(nits[k], 10000.0), f, s);
            if (inX(x)) DrawPlotLine(dl, ImVec2(x, y0), ImVec2(x, y1), cc[k], 1.4f);
        };
        if (s.histoMode == 2) {
            mark(0, top, bot);
        } else if (s.histoMode == 0) {
            const float rowH = (bot - top) / 4.0f;
            for (int k = 0; k < 4; ++k) mark(k, top + rowH * k, top + rowH * (k + 1));
        } else {
            for (int k = 1; k < 4; ++k) if (s.histoChannelEnabled[k - 1]) mark(k, top, bot);
        }
        dl->PopClipRect();
    }
}

void HistogramScope::DrawControls(Settings& s) {
    const float u = UiScale();
    static const char* kModes[] = { "LRGB rows", "Overlay", "Luma" };
    ui::SegmentedRow("Mode", &s.histoMode, kModes, 3);
    UiResetRow(s.histoMode, UiDefaults().histoMode);
    UiTip("LRGB rows: four stacked bands (luma, R, G, B). Overlay: the RGB channels "
          "drawn over each other in one band. Luma: a single luminance band. Which "
          "primaries R, G and B are measured in is set under Source > RGB primaries.");
    // Channels and Colorize only affect the overlay renderer; hide them in
    // the other modes.
    if (s.histoMode == 1) {
        static const char* kNames[3] = { "R", "G", "B" };
        static const ImU32 kOn[3] = { IM_COL32(230, 51, 51, 255), IM_COL32(51, 217, 51, 255), IM_COL32(77, 128, 255, 255) };
        ui::BeginRow("Channels");
        ui::AlignRowRight(ui::ChipWidth("R") + ui::ChipWidth("G") + ui::ChipWidth("B") + 12.0f * u);
        for (int i = 0; i < 3; ++i) {
            if (i > 0) ImGui::SameLine(0.0f, 6.0f * u);
            if (ui::Chip(kNames[i], s.histoChannelEnabled[i], kOn[i])) s.histoChannelEnabled[i] = !s.histoChannelEnabled[i];
            UiReset(s.histoChannelEnabled[i], true);
        }
        ui::EndRow();
        ui::ToggleRow("Colorize", &s.histoColorize);
        UiResetRow(s.histoColorize, UiDefaults().histoColorize);
        UiTip("Draw each overlaid channel in its own color instead of monochrome.");
    }
    // Friendly 0..100 brightness, log-mapped to gain (wide range, low default).
    ui::GainRow("Brightness", &s.histoGain, 2e-6f, 1e-3f);
    UiResetRow(s.histoGain, UiDefaults().histoGain);
    UiTip("How strongly pixel counts light up the plot (log scale). Raise it to see "
          "rare values, lower it if common values bloom.");
    ui::ToggleRow("Zoom to SDR white", &s.histoSdrWhiteZoom);
    UiResetRow(s.histoSdrWhiteZoom, UiDefaults().histoSdrWhiteZoom);
    UiTip("Rescale the nit axis so it ends at the current Windows SDR-white level "
          "instead of 10,000 nits - an SDR-range view of the signal.");
}

void HistogramScope::Shutdown() {
    cs_.Reset(); vs_.Reset(); ps_.Reset(); computeCB_.Reset(); graphCB_.Reset(); linear_.Reset();
    histTex_.Reset(); histUAV_.Reset(); histSRV_.Reset();
    rt_.Reset(); rtv_.Reset(); rtSRV_.Reset();
    context_.Reset(); device_.Reset();
}
