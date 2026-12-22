#include "PostFx.hpp"
#include "core/Log.hpp"

#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

namespace postfx {

namespace {

// Fullscreen triangle (no vertex buffer needed) + single-pass Motion Blur + Saturation/Vibrance/Contrast.
constexpr const char* vsSource = R"hlsl(
struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};
VSOut main(uint id : SV_VertexID) {
    VSOut o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}
)hlsl";

constexpr const char* psSource = R"hlsl(
Texture2D sceneTex : register(t0);
Texture2D history  : register(t1);
SamplerState samp  : register(s0);

cbuffer Params : register(b0) {
    float blurAlpha;   // 0 when Motion Blur off, else dt-normalized EMA weight [0..0.78]
    float saturation;  // 1.0 neutral
    float contrast;    // 1.0 neutral
    float vibrance;    // 0.0 neutral
    float isHdr;       // 1.0 for scRGB float16 backbuffers (do not clamp [0,1])
    float centerClear; // 0.0 uniform blur .. 1.0 keep crosshair centre sharp
    float2 _pad;
};

struct PSOut {
    float4 shown : SV_Target0;
    float4 trail : SV_Target1; // next frame's history: blurred, never graded, or the grading would feed on itself
};

PSOut main(float4 pos : SV_Position, float2 uv : TEXCOORD0) {
    float4 cur = sceneTex.Sample(samp, uv);
    float3 col = cur.rgb;
    if (blurAlpha > 0.001) {
        float eff = blurAlpha;
        if (centerClear > 0.001) {
            float2 d = (uv - 0.5) * float2(1.7778, 1.0);
            float edge = smoothstep(0.10, 0.55, length(d));
            eff *= lerp(1.0, edge, centerClear);
        }
        float3 prev = history.Sample(samp, uv).rgb;
        col = lerp(col, prev, eff);
    }
    PSOut o;
    o.trail = float4(col, cur.a);
    if (abs(saturation - 1.0) > 0.001 || abs(vibrance) > 0.001 || abs(contrast - 1.0) > 0.001) {
        float luma = dot(col, float3(0.2126, 0.7152, 0.0722));
        if (abs(vibrance) > 0.001) {
            float mx = max(col.r, max(col.g, col.b));
            float mn = min(col.r, min(col.g, col.b));
            float sat = mx - mn;
            float boost = vibrance * (1.0 - saturate(sat));
            col = lerp(float3(luma, luma, luma), col, 1.0 + boost);
        }
        col = lerp(float3(luma, luma, luma), col, saturation);
        col = (col - 0.5) * contrast + 0.5;
        if (isHdr < 0.5) col = saturate(col);
        else col = max(col, 0.0);
    }
    o.shown = float4(col, cur.a);
    return o;
}
)hlsl";

std::atomic<bool> mbOn{false};
std::atomic<float> mbStrength{0.45f};
std::atomic<float> mbMaxAlpha{0.78f};
std::atomic<float> mbCenterClear{0.f};
std::atomic<bool> mbPauseInUi{false};
std::atomic<bool> uiPausedNow{false};
std::atomic<bool> satOn{false};
std::atomic<float> satVal{1.25f};
std::atomic<float> satContrast{1.0f};
std::atomic<float> satVibrance{0.0f};

std::mutex blobLock;
std::vector<uint8_t> vsBytecode;
std::vector<uint8_t> psBytecode;
bool compiled = false;

// Render-thread-only GPU objects (never touched from worker thread).
ID3D11Device* gpuDev = nullptr;
ID3D11VertexShader* vs = nullptr;
ID3D11PixelShader* ps = nullptr;
ID3D11Buffer* cb = nullptr;
ID3D11SamplerState* samp = nullptr;
ID3D11BlendState* blend = nullptr;
ID3D11RasterizerState* rast = nullptr;
ID3D11DepthStencilState* dss = nullptr;

ID3D11Texture2D* sceneTex = nullptr;
ID3D11ShaderResourceView* sceneSrv = nullptr;
// the blurred picture before grading: one is read while the other is written, then they swap
struct History {
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
};
History history[2];
int newest = 0;
UINT texW = 0, texH = 0;
DXGI_FORMAT texFmt = DXGI_FORMAT_UNKNOWN;
bool primed = false;
bool loggedMsaa = false;
LARGE_INTEGER qpf{};
LARGE_INTEGER lastFrame{};

struct CbData {
    float blurAlpha, saturation, contrast, vibrance;
    float isHdr, centerClear, pad1, pad2;
};

template <class T>
void drop(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

void dropHistory() {
    for (auto& h : history) {
        drop(h.rtv);
        drop(h.srv);
        drop(h.tex);
    }
    primed = false;
}

void dropTextures() {
    drop(sceneSrv);
    drop(sceneTex);
    dropHistory();
    texW = texH = 0;
    texFmt = DXGI_FORMAT_UNKNOWN;
}

void dropAllGpu() {
    dropTextures();
    drop(vs);
    drop(ps);
    drop(cb);
    drop(samp);
    drop(blend);
    drop(rast);
    drop(dss);
    gpuDev = nullptr;
}

bool ensurePipeline(ID3D11Device* dev) {
    if (gpuDev == dev && vs && ps && cb && samp && blend && rast && dss) return true;
    dropAllGpu();
    std::vector<uint8_t> vbc, pbc;
    {
        std::scoped_lock g(blobLock);
        vbc = vsBytecode;
        pbc = psBytecode;
    }
    if (vbc.empty() || pbc.empty()) return false;
    if (FAILED(dev->CreateVertexShader(vbc.data(), vbc.size(), nullptr, &vs))) return false;
    if (FAILED(dev->CreatePixelShader(pbc.data(), pbc.size(), nullptr, &ps))) {
        dropAllGpu();
        return false;
    }
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(CbData);
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(dev->CreateBuffer(&bd, nullptr, &cb))) {
        dropAllGpu();
        return false;
    }
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (FAILED(dev->CreateSamplerState(&sd, &samp))) {
        dropAllGpu();
        return false;
    }
    D3D11_BLEND_DESC bld{};
    bld.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(dev->CreateBlendState(&bld, &blend))) {
        dropAllGpu();
        return false;
    }
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    if (FAILED(dev->CreateRasterizerState(&rd, &rast))) {
        dropAllGpu();
        return false;
    }
    D3D11_DEPTH_STENCIL_DESC dsd{};
    dsd.DepthEnable = FALSE;
    dsd.StencilEnable = FALSE;
    if (FAILED(dev->CreateDepthStencilState(&dsd, &dss))) {
        dropAllGpu();
        return false;
    }
    gpuDev = dev;
    return true;
}

bool ensureTextures(ID3D11Device* dev, UINT w, UINT h, DXGI_FORMAT fmt, bool wantHistory) {
    if (!sceneTex || texW != w || texH != h || texFmt != fmt) dropTextures();
    // without Motion Blur the history goes stale, and its memory is not needed
    if (!wantHistory) dropHistory();
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (!sceneTex) {
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &sceneTex)) ||
            FAILED(dev->CreateShaderResourceView(sceneTex, nullptr, &sceneSrv))) {
            dropTextures();
            return false;
        }
        texW = w;
        texH = h;
        texFmt = fmt;
    }
    if (wantHistory && !history[0].tex) {
        td.BindFlags |= D3D11_BIND_RENDER_TARGET;
        for (auto& one : history) {
            if (FAILED(dev->CreateTexture2D(&td, nullptr, &one.tex)) ||
                FAILED(dev->CreateShaderResourceView(one.tex, nullptr, &one.srv)) ||
                FAILED(dev->CreateRenderTargetView(one.tex, nullptr, &one.rtv))) {
                dropTextures();
                return false;
            }
        }
    }
    return true;
}

}

void prepare() {
    QueryPerformanceFrequency(&qpf);
    std::scoped_lock g(blobLock);
    if (compiled) return;
    ID3DBlob* vb = nullptr;
    ID3DBlob* pb = nullptr;
    ID3DBlob* err = nullptr;
    HRESULT hv = D3DCompile(vsSource, std::strlen(vsSource), "postfx_vs", nullptr, nullptr, "main", "vs_4_0",
                            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vb, &err);
    drop(err);
    HRESULT hp = D3DCompile(psSource, std::strlen(psSource), "postfx_ps", nullptr, nullptr, "main", "ps_4_0",
                            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &pb, &err);
    drop(err);
    if (SUCCEEDED(hv) && SUCCEEDED(hp) && vb && pb) {
        vsBytecode.assign(static_cast<const uint8_t*>(vb->GetBufferPointer()),
                          static_cast<const uint8_t*>(vb->GetBufferPointer()) + vb->GetBufferSize());
        psBytecode.assign(static_cast<const uint8_t*>(pb->GetBufferPointer()),
                          static_cast<const uint8_t*>(pb->GetBufferPointer()) + pb->GetBufferSize());
        compiled = true;
    } else {
        logger::warn("postfx: shader compile failed");
    }
    drop(vb);
    drop(pb);
}

bool active() {
    if (!compiled) return false;
    bool mb = mbOn.load(std::memory_order_relaxed) && !(mbPauseInUi.load(std::memory_order_relaxed) && uiPausedNow.load(std::memory_order_relaxed));
    return mb || satOn.load(std::memory_order_relaxed);
}

void setMotionBlur(bool enabled, float strength, float maxAlpha, float centerClear, bool pauseInUi) {
    mbStrength.store(std::clamp(strength, 0.f, 1.f), std::memory_order_relaxed);
    mbMaxAlpha.store(std::clamp(maxAlpha, 0.25f, 0.78f), std::memory_order_relaxed);
    mbCenterClear.store(std::clamp(centerClear, 0.f, 1.f), std::memory_order_relaxed);
    mbPauseInUi.store(pauseInUi, std::memory_order_relaxed);
    mbOn.store(enabled, std::memory_order_release);
}

void setUiPaused(bool paused) { uiPausedNow.store(paused, std::memory_order_relaxed); }

void setSaturation(bool enabled, float saturation, float contrast, float vibrance) {
    satVal.store(std::clamp(saturation, 0.f, 2.5f), std::memory_order_relaxed);
    satContrast.store(std::clamp(contrast, 0.5f, 1.8f), std::memory_order_relaxed);
    satVibrance.store(std::clamp(vibrance, -0.5f, 1.0f), std::memory_order_relaxed);
    satOn.store(enabled, std::memory_order_release);
}

void reset() { dropAllGpu(); }

void rest() {
    if (sceneTex && !mbOn.load(std::memory_order_relaxed) && !satOn.load(std::memory_order_relaxed)) dropTextures();
}

void apply(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Resource* back, ID3D11RenderTargetView* rtv) {
    if (!dev || !ctx || !back || !rtv) {
        dropAllGpu();
        return;
    }
    const bool wantMb = mbOn.load(std::memory_order_acquire) &&
                        !(mbPauseInUi.load(std::memory_order_relaxed) && uiPausedNow.load(std::memory_order_relaxed));
    const bool wantSat = satOn.load(std::memory_order_acquire);
    if (!wantMb && !wantSat) {
        if (sceneTex) dropTextures();
        return;
    }
    ID3D11Texture2D* backTex = nullptr;
    if (FAILED(back->QueryInterface(IID_PPV_ARGS(&backTex)))) return;
    D3D11_TEXTURE2D_DESC bd{};
    backTex->GetDesc(&bd);
    backTex->Release();
    if (bd.Width == 0 || bd.Height == 0) return;
    if (bd.SampleDesc.Count > 1) {
        if (!loggedMsaa) {
            loggedMsaa = true;
            logger::info("postfx: skipped on multisampled backbuffer");
        }
        return;
    }
    if (!ensurePipeline(dev) || !ensureTextures(dev, bd.Width, bd.Height, bd.Format, wantMb)) return;

    // Frame-rate normalized motion blur blend weight (0 frames of input delay: blends frame N with previous EMA)
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    float dt = (lastFrame.QuadPart && qpf.QuadPart) ? float(double(now.QuadPart - lastFrame.QuadPart) / double(qpf.QuadPart)) : (1.f / 60.f);
    lastFrame = now;
    // after a pause (the menu, a game screen) the history shows a picture from before it
    if (dt > 0.25f) primed = false;
    dt = std::clamp(dt, 0.0005f, 0.1f);

    ctx->CopyResource(sceneTex, back);

    float blurAlpha = 0.f;
    if (wantMb && primed) {
        // Strength [0..1] maps to a decay time constant tau [0.004s..0.045s], clamped <= maxAlpha so motion never smears infinitely.
        float s = mbStrength.load(std::memory_order_relaxed);
        float cap = mbMaxAlpha.load(std::memory_order_relaxed);
        float tau = 0.004f + s * 0.041f;
        blurAlpha = std::clamp(std::exp(-dt / tau), 0.f, cap);
    }

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(ctx->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        auto* p = static_cast<CbData*>(mapped.pData);
        p->blurAlpha = blurAlpha;
        p->saturation = wantSat ? satVal.load(std::memory_order_relaxed) : 1.f;
        p->contrast = wantSat ? satContrast.load(std::memory_order_relaxed) : 1.f;
        p->vibrance = wantSat ? satVibrance.load(std::memory_order_relaxed) : 0.f;
        p->isHdr = bd.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 1.f : 0.f;
        p->centerClear = wantMb ? mbCenterClear.load(std::memory_order_relaxed) : 0.f;
        p->pad1 = p->pad2 = 0.f;
        ctx->Unmap(cb, 0);
    }

    // Save EVERY D3D11 pipeline state slot we touch so DX11 Minecraft rendering is never corrupted.
    struct SavedState {
        ID3D11RenderTargetView* rtv = nullptr;
        ID3D11DepthStencilView* dsv = nullptr;
        ID3D11VertexShader* vs = nullptr;
        ID3D11PixelShader* ps = nullptr;
        ID3D11GeometryShader* gs = nullptr;
        ID3D11InputLayout* il = nullptr;
        D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
        ID3D11Buffer* psCb = nullptr;
        ID3D11ShaderResourceView* psSrv[2]{};
        ID3D11SamplerState* psSamp = nullptr;
        ID3D11BlendState* bs = nullptr;
        FLOAT bf[4]{};
        UINT sm = 0;
        ID3D11RasterizerState* rs = nullptr;
        ID3D11DepthStencilState* dss = nullptr;
        UINT sr = 0;
        UINT vpCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        D3D11_VIEWPORT vps[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
    } st;

    ctx->OMGetRenderTargets(1, &st.rtv, &st.dsv);
    ctx->VSGetShader(&st.vs, nullptr, nullptr);
    ctx->PSGetShader(&st.ps, nullptr, nullptr);
    ctx->GSGetShader(&st.gs, nullptr, nullptr);
    ctx->IAGetInputLayout(&st.il);
    ctx->IAGetPrimitiveTopology(&st.topo);
    ctx->PSGetConstantBuffers(0, 1, &st.psCb);
    ctx->PSGetShaderResources(0, 2, st.psSrv);
    ctx->PSGetSamplers(0, 1, &st.psSamp);
    ctx->OMGetBlendState(&st.bs, st.bf, &st.sm);
    ctx->RSGetState(&st.rs);
    ctx->OMGetDepthStencilState(&st.dss, &st.sr);
    ctx->RSGetViewports(&st.vpCount, st.vps);

    D3D11_VIEWPORT vp{0.f, 0.f, float(bd.Width), float(bd.Height), 0.f, 1.f};
    const int next = newest ^ 1;
    ID3D11ShaderResourceView* srvs[2] = {sceneSrv, wantMb ? history[newest].srv : nullptr};
    ID3D11RenderTargetView* targets[2] = {rtv, wantMb ? history[next].rtv : nullptr};
    FLOAT zeroBf[4]{0.f, 0.f, 0.f, 0.f};

    ctx->OMSetRenderTargets(wantMb ? 2 : 1, targets, nullptr);
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetState(rast);
    ctx->OMSetBlendState(blend, zeroBf, 0xFFFFFFFF);
    ctx->OMSetDepthStencilState(dss, 0);
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs, nullptr, 0);
    ctx->GSSetShader(nullptr, nullptr, 0);
    ctx->PSSetShader(ps, nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ctx->PSSetShaderResources(0, 2, srvs);
    ctx->PSSetSamplers(0, 1, &samp);
    ctx->Draw(3, 0);

    ID3D11ShaderResourceView* nulls[2]{nullptr, nullptr};
    ctx->PSSetShaderResources(0, 2, nulls);
    if (wantMb) {
        newest = next;
        primed = true;
    }
    static std::atomic<bool> blurTold{false}, gradeTold{false};
    if (blurAlpha > 0.f) logger::once(blurTold, "motion blur: first blended frame");
    if (wantSat) logger::once(gradeTold, "saturation: first graded frame");

    // Restore D3D11 state cleanly
    ctx->OMSetRenderTargets(1, &st.rtv, st.dsv);
    ctx->RSSetViewports(st.vpCount, st.vps);
    ctx->RSSetState(st.rs);
    ctx->OMSetBlendState(st.bs, st.bf, st.sm);
    ctx->OMSetDepthStencilState(st.dss, st.sr);
    ctx->IASetInputLayout(st.il);
    ctx->IASetPrimitiveTopology(st.topo);
    ctx->VSSetShader(st.vs, nullptr, 0);
    ctx->GSSetShader(st.gs, nullptr, 0);
    ctx->PSSetShader(st.ps, nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, &st.psCb);
    ctx->PSSetShaderResources(0, 2, st.psSrv);
    ctx->PSSetSamplers(0, 1, &st.psSamp);

    drop(st.rtv);
    drop(st.dsv);
    drop(st.vs);
    drop(st.ps);
    drop(st.gs);
    drop(st.il);
    drop(st.psCb);
    drop(st.psSrv[0]);
    drop(st.psSrv[1]);
    drop(st.psSamp);
    drop(st.bs);
    drop(st.rs);
    drop(st.dss);
}

}
