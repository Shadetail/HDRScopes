#include "compute/PeakMeter.h"
#include "util/ShaderCompiler.h"
#include <cstring>

namespace {
struct PCB { INT cropX, cropY, cropW, cropH; UINT srcW, srcH, primaries, p1; };
inline UINT DivUp(UINT a, UINT b) { return (a + b - 1) / b; }
constexpr UINT kBufBytes = 40;  // { L, R, G, B, fraction, wholeLo, wholeHi, R709, G709, B709 }
}

bool PeakMeter::Init(ID3D11Device* device) {
    device_ = device;
    device_->GetImmediateContext(&context_);
    cs_ = shader::MakeCompute(device, L"peak_cs.hlsl", "CSPeak");
    if (!cs_) return false;

    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = sizeof(PCB); bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device_->CreateBuffer(&bd, nullptr, &cb_))) return false;

    // Raw UAV so the shader can InterlockedMax/InterlockedAdd into it.
    bd = {};
    bd.ByteWidth = kBufBytes; bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    if (FAILED(device_->CreateBuffer(&bd, nullptr, &buf_))) return false;
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = DXGI_FORMAT_R32_TYPELESS;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = kBufBytes / 4;
    ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    if (FAILED(device_->CreateUnorderedAccessView(buf_.Get(), &ud, &uav_))) return false;

    bd = {};
    bd.ByteWidth = kBufBytes; bd.Usage = D3D11_USAGE_STAGING;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    for (auto& s : staging_)
        if (FAILED(device_->CreateBuffer(&bd, nullptr, &s))) return false;
    return true;
}

bool PeakMeter::Measure(ID3D11ShaderResourceView* srv, UINT srcW, UINT srcH,
                        int cropX, int cropY, int cropW, int cropH,
                        primaries::Space rgbPrimaries, Result& out) {
    if (!srv || !cs_ || cropW <= 0 || cropH <= 0) {
        if (haveLast_) out = last_;
        return haveLast_;
    }

    D3D11_MAPPED_SUBRESOURCE ms;
    if (SUCCEEDED(context_->Map(cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        PCB* cb = (PCB*)ms.pData;
        cb->cropX = cropX; cb->cropY = cropY; cb->cropW = cropW; cb->cropH = cropH;
        cb->srcW = srcW; cb->srcH = srcH; cb->primaries = (UINT)rgbPrimaries; cb->p1 = 0;
        context_->Unmap(cb_.Get(), 0);
    }

    const UINT zero[4] = { 0, 0, 0, 0 };
    context_->ClearUnorderedAccessViewUint(uav_.Get(), zero);
    ID3D11Buffer* cbs[] = { cb_.Get() };
    context_->CSSetConstantBuffers(0, 1, cbs);
    ID3D11UnorderedAccessView* uavs[] = { uav_.Get() };
    context_->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
    ID3D11ShaderResourceView* srvs[] = { srv };
    context_->CSSetShaderResources(0, 1, srvs);
    context_->CSSetShader(cs_.Get(), nullptr, 0);
    context_->Dispatch(DivUp((UINT)cropW, 8), DivUp((UINT)cropH, 8), 1);
    ID3D11UnorderedAccessView* nUAV[] = { nullptr };
    context_->CSSetUnorderedAccessViews(0, 1, nUAV, nullptr);
    ID3D11ShaderResourceView* nSRV[] = { nullptr };
    context_->CSSetShaderResources(0, 1, nSRV);

    // Copy this frame's result and read the one copied earlier. Remember the
    // pixel count that copy was summed over — the crop may change before it
    // is read back.
    int writeIdx = writeIdx_;
    int readIdx = 1 - writeIdx_;
    context_->CopyResource(staging_[writeIdx].Get(), buf_.Get());
    pending_[writeIdx] = true;
    pendingPx_[writeIdx] = (uint64_t)cropW * (uint64_t)cropH;

    // DO_NOT_WAIT: when the GPU hasn't finished the earlier copy yet, keep
    // showing the previous value instead of stalling the frame - and keep that
    // copy to try again next frame (this frame's result overwrites the same
    // buffer meanwhile). Swapping regardless would overwrite each copy before
    // it is ever read while the GPU runs a frame or more behind, as it does
    // next to a GPU-bound game, and the readout would freeze on an old value.
    if (!pending_[readIdx]) {
        writeIdx_ = readIdx;
    } else if (SUCCEEDED(context_->Map(staging_[readIdx].Get(), 0, D3D11_MAP_READ,
                                       D3D11_MAP_FLAG_DO_NOT_WAIT, &ms))) {
        const uint32_t* bits = (const uint32_t*)ms.pData;
        memcpy(&last_.lum, &bits[0], sizeof(float));
        memcpy(last_.rgb, &bits[1], sizeof(last_.rgb));
        memcpy(last_.rgb709, &bits[7], sizeof(last_.rgb709));
        // Luminance sum: fixed point, 32 fractional bits below a 64-bit whole
        // part (see the shader).
        const double sum = (double)(((uint64_t)bits[6] << 32) | bits[5]) + bits[4] / 4294967296.0;
        last_.avgLum = (float)(sum / (double)pendingPx_[readIdx]);
        context_->Unmap(staging_[readIdx].Get(), 0);
        pending_[readIdx] = false;
        writeIdx_ = readIdx;
        haveLast_ = true;
    }
    if (haveLast_) out = last_;
    return haveLast_;
}

void PeakMeter::Shutdown() {
    cs_.Reset(); cb_.Reset(); buf_.Reset(); uav_.Reset();
    for (auto& s : staging_) s.Reset();
    context_.Reset(); device_.Reset();
}
