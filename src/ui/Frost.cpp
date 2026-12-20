#include "Frost.hpp"
#include "core/Log.hpp"
#include "hook/Dx.hpp"

#include <d3d11.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace frost {

namespace {

ID3D11Texture2D* copy = nullptr;
// every mip, for GenerateMips, and the one low mip the panels show
ID3D11ShaderResourceView* chain = nullptr;
ID3D11ShaderResourceView* soft = nullptr;
ID3D11Texture2D* staging = nullptr;
D3D11_TEXTURE2D_DESC shape{};
DXGI_FORMAT refused = DXGI_FORMAT_UNKNOWN;
UINT readLevel = 0;
bool filled = false, active = false, reading = false;
int readAge = 0;
ULONGLONG readAt = 0, copiedAt = 0;
// brightness per texel of the read level
std::vector<float> light;
int lightW = 0, lightH = 0;

template <class T>
void drop(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

void release() {
    drop(soft);
    drop(chain);
    drop(copy);
    drop(staging);
    shape = {};
    filled = reading = false;
    light.clear();
    lightW = lightH = 0;
}

UINT levels(UINT w, UINT h) {
    UINT n = 1;
    while ((std::max(w, h) >> n) > 0) n++;
    return n;
}

bool make(ID3D11Device* dev, const D3D11_TEXTURE2D_DESC& back) {
    UINT support = 0;
    if (FAILED(dev->CheckFormatSupport(back.Format, &support)) || !(support & D3D11_FORMAT_SUPPORT_MIP_AUTOGEN)) return false;
    D3D11_TEXTURE2D_DESC d{};
    d.Width = back.Width, d.Height = back.Height, d.MipLevels = 0, d.ArraySize = 1, d.Format = back.Format;
    d.SampleDesc.Count = 1, d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &copy)) || FAILED(dev->CreateShaderResourceView(copy, nullptr, &chain))) return false;
    UINT count = levels(d.Width, d.Height);
    // about 16 pixels of the frame to a texel at 1080p, a little more on larger displays
    UINT blur = std::clamp(UINT(std::lround(std::log2(float(d.Height) / 67.5f))), 1u, count - 1);
    D3D11_SHADER_RESOURCE_VIEW_DESC v{};
    v.Format = d.Format, v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    v.Texture2D.MostDetailedMip = blur, v.Texture2D.MipLevels = 1;
    if (FAILED(dev->CreateShaderResourceView(copy, &v, &soft))) return false;
    // about 120 texels across: enough for the panels, a few kilobytes to read
    readLevel = 0;
    while ((d.Width >> readLevel) > 128 && readLevel + 1 < count) readLevel++;
    D3D11_TEXTURE2D_DESC r{};
    r.Width = std::max(1u, d.Width >> readLevel), r.Height = std::max(1u, d.Height >> readLevel);
    r.MipLevels = 1, r.ArraySize = 1, r.Format = d.Format, r.SampleDesc.Count = 1;
    r.Usage = D3D11_USAGE_STAGING, r.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(dev->CreateTexture2D(&r, nullptr, &staging))) return false;
    shape = back;
    return true;
}

float half(uint16_t h) {
    int e = (h >> 10) & 0x1f, m = h & 0x3ff;
    float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? 1.f : std::ldexp(float(m | 0x400), e - 25);
    return h & 0x8000 ? -v : v;
}

// the brightness of each texel as the eye takes it, 0 to 1
void toLight(DXGI_FORMAT f, const uint8_t* src, UINT pitch, int w, int h) {
    light.resize(size_t(w) * size_t(h));
    for (int y = 0; y < h; y++) {
        const uint8_t* row = src + size_t(y) * pitch;
        for (int x = 0; x < w; x++) {
            float r, g, b;
            switch (f) {
            case DXGI_FORMAT_R8G8B8A8_UNORM:
            case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
                r = row[x * 4] / 255.f, g = row[x * 4 + 1] / 255.f, b = row[x * 4 + 2] / 255.f;
                break;
            case DXGI_FORMAT_B8G8R8A8_UNORM:
            case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            case DXGI_FORMAT_B8G8R8X8_UNORM:
                r = row[x * 4 + 2] / 255.f, g = row[x * 4 + 1] / 255.f, b = row[x * 4] / 255.f;
                break;
            case DXGI_FORMAT_R10G10B10A2_UNORM: {
                uint32_t p;
                std::memcpy(&p, row + x * 4, 4);
                r = float(p & 0x3ff) / 1023.f, g = float((p >> 10) & 0x3ff) / 1023.f, b = float((p >> 20) & 0x3ff) / 1023.f;
                break;
            }
            case DXGI_FORMAT_R16G16B16A16_FLOAT: {
                uint16_t p[3];
                std::memcpy(p, row + x * 8, 6);
                // scRGB: linear, 1.0 is SDR white
                auto encoded = [](uint16_t v) { return std::pow(std::clamp(half(v), 0.f, 1.f), 1.f / 2.2f); };
                r = encoded(p[0]), g = encoded(p[1]), b = encoded(p[2]);
                break;
            }
            default:
                light.clear();
                lightW = lightH = 0;
                return;
            }
            light[size_t(y) * size_t(w) + size_t(x)] = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        }
    }
    lightW = w, lightH = h;
}

// The small mip goes to the staging texture, which is mapped a few frames later without waiting, so a GPU that is
// behind never stalls the frame.
void read(ID3D11DeviceContext* ctx) {
    if (reading) {
        if (++readAge < 3) return;
        D3D11_MAPPED_SUBRESOURCE m{};
        HRESULT hr = ctx->Map(staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING && readAge < 60) return;
        if (SUCCEEDED(hr)) {
            D3D11_TEXTURE2D_DESC r{};
            staging->GetDesc(&r);
            toLight(r.Format, static_cast<const uint8_t*>(m.pData), m.RowPitch, int(r.Width), int(r.Height));
            ctx->Unmap(staging, 0);
        }
        reading = false;
        readAt = GetTickCount64();
        return;
    }
    if (GetTickCount64() - readAt < 150) return;
    ctx->CopySubresourceRegion(staging, 0, 0, 0, 0, copy, readLevel, nullptr);
    reading = true;
    readAge = 0;
}

void onImage(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Resource* back) {
    if (!dev) release();
    if (!dev || !active) return;
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(back->QueryInterface(IID_PPV_ARGS(&tex)))) return;
    D3D11_TEXTURE2D_DESC bd{};
    tex->GetDesc(&bd);
    tex->Release();
    if (bd.SampleDesc.Count != 1 || bd.Format == refused) return;
    if (!copy || bd.Width != shape.Width || bd.Height != shape.Height || bd.Format != shape.Format) {
        release();
        if (!make(dev, bd)) {
            release();
            refused = bd.Format;
            logger::info("frost: no blurred copy of the game's image (format {}), the panels stay clear glass", int(bd.Format));
            return;
        }
    }
    // ten copies a second: behind a blur that is as smooth as every frame, at a tenth of the cost
    if (!filled || GetTickCount64() - copiedAt >= 100) {
        ctx->CopySubresourceRegion(copy, 0, 0, 0, 0, back, 0, nullptr);
        ctx->GenerateMips(chain);
        filled = true;
        copiedAt = GetTickCount64();
    }
    read(ctx);
}

}

void install() { dx::onPostImage(onImage); }

void use() { active = true; }

void rest() {
    active = false;
    if (copy) release();
}

ImTextureID blurred() { return filled && soft ? ImTextureID(reinterpret_cast<uintptr_t>(soft)) : 0; }

ImVec2 uv(ImVec2 screen) {
    ImVec2 view = ImGui::GetIO().DisplaySize;
    return {screen.x / std::max(1.f, view.x), screen.y / std::max(1.f, view.y)};
}

float brightness(ImVec2 a, ImVec2 b) {
    if (light.empty()) return -1.f;
    ImVec2 view = ImGui::GetIO().DisplaySize;
    auto column = [&](float x) { return std::clamp(int(x / std::max(1.f, view.x) * float(lightW)), 0, lightW - 1); };
    auto line = [&](float y) { return std::clamp(int(y / std::max(1.f, view.y) * float(lightH)), 0, lightH - 1); };
    int x0 = column(a.x), x1 = column(b.x), y0 = line(a.y), y1 = line(b.y);
    float sum = 0.f, most = 0.f;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            float v = light[size_t(y) * size_t(lightW) + size_t(x)];
            sum += v;
            most = std::max(most, v);
        }
    float mean = sum / float((x1 - x0 + 1) * (y1 - y0 + 1));
    return (mean + most) * 0.5f;
}

}
