#include "ItemIcons.hpp"
#include "core/Image.hpp"
#include "core/Paths.hpp"
#include "hook/Dx.hpp"
#include "ui/Ui.hpp"

#include <windows.h>
#include <d3d11.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace icons {

namespace {

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
};

struct Shot {
    ID3D11Texture2D* staging = nullptr;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    int w = 0, h = 0, age = 0;
    bool pending = false;
};

struct Icon {
    ID3D11ShaderResourceView* view = nullptr;
    ULONGLONG taken = 0;
    bool clean = false;
    bool captured = false;
    unsigned gameplayAttempts = 0;
    Shot shot;
    // the pixels of the current icon; a copy that matches them changes nothing
    std::vector<uint8_t> pixels;
};

struct Preload {
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    bool captured = false;
    bool clean = false;
};

struct DiskWrite {
    int kind = -1;
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};

// Render-thread state (list, loaded) is never accessed under a lock held across COM or disk I/O.
// Short-lived locks only guard cross-thread handoff buffers (spotted rects, published SRVs, disk write queue).
std::mutex spottedLock;
std::array<Rect, maxKinds> spotted{};
std::atomic<unsigned> gameplayWanted{0};

std::mutex viewLock;
std::array<ID3D11ShaderResourceView*, maxKinds> publishedViews{};
std::array<bool, maxKinds> publishedCaptured{};

std::mutex diskLock;
std::vector<DiskWrite> diskQueue;

std::array<Icon, maxKinds> list{};
std::array<Preload, maxKinds> preloaded{};
std::vector<std::string> names;
std::vector<std::string> vanillas;
bool loaded = false;

// During gameplay only bootstrap missing pack captures, with a strict per-kind session budget.
// Refresh existing captures only while the menu is open. Vanilla/cached icons remain available.
constexpr ULONGLONG retryMs = 4000, softRetryMs = 15000, refreshMs = 30000;
constexpr unsigned maxGameplayAttempts = 2;

void updateGameplayWanted(int kind) {
    const auto& icon = list[size_t(kind)];
    const unsigned bit = 1u << kind;
    if (!icon.captured && icon.gameplayAttempts < maxGameplayAttempts)
        gameplayWanted.fetch_or(bit, std::memory_order_relaxed);
    else
        gameplayWanted.fetch_and(~bit, std::memory_order_relaxed);
}

std::filesystem::path fileOf(int kind) { return paths::root() / L"icons" / (names[size_t(kind)] + ".rgba"); }

float half(uint16_t h) {
    int e = (h >> 10) & 0x1f, m = h & 0x3ff;
    float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? 1.f : std::ldexp(float(m | 0x400), e - 25);
    return h & 0x8000 ? -v : v;
}

uint8_t unit(float v) { return uint8_t(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); }

bool toRgba(DXGI_FORMAT f, const uint8_t* src, UINT pitch, int w, int h, std::vector<uint8_t>& out) {
    out.resize(size_t(w) * h * 4);
    for (int y = 0; y < h; y++) {
        const uint8_t* row = src + size_t(y) * pitch;
        uint8_t* o = out.data() + size_t(y) * w * 4;
        for (int x = 0; x < w; x++, o += 4) {
            switch (f) {
            case DXGI_FORMAT_R8G8B8A8_UNORM:
            case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
                std::memcpy(o, row + x * 4, 3);
                break;
            case DXGI_FORMAT_B8G8R8A8_UNORM:
            case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            case DXGI_FORMAT_B8G8R8X8_UNORM:
                o[0] = row[x * 4 + 2], o[1] = row[x * 4 + 1], o[2] = row[x * 4];
                break;
            case DXGI_FORMAT_R10G10B10A2_UNORM: {
                uint32_t p;
                std::memcpy(&p, row + x * 4, 4);
                o[0] = uint8_t((p & 0x3ff) >> 2), o[1] = uint8_t(((p >> 10) & 0x3ff) >> 2), o[2] = uint8_t(((p >> 20) & 0x3ff) >> 2);
                break;
            }
            case DXGI_FORMAT_R16G16B16A16_FLOAT: {
                uint16_t p[3];
                std::memcpy(p, row + x * 8, 6);
                // scRGB: linear, 1.0 is SDR white
                for (int i = 0; i < 3; i++) o[i] = unit(std::pow(std::clamp(half(p[i]), 0.f, 1.f), 1.f / 2.2f));
                break;
            }
            default:
                return false;
            }
            o[3] = 255;
        }
    }
    return true;
}

// Spread of the outer ring of pixels. A slot in the inventory has a flat background, one in the hotbar shows the
// world behind it; the flat ones give clean icons.
float borderNoise(const std::vector<uint8_t>& px, int w, int h) {
    double sum[3]{}, sq[3]{};
    int n = 0;
    auto add = [&](int x, int y) {
        const uint8_t* p = &px[(size_t(y) * w + x) * 4];
        for (int i = 0; i < 3; i++) sum[i] += p[i], sq[i] += double(p[i]) * p[i];
        n++;
    };
    for (int x = 0; x < w; x++) add(x, 0), add(x, h - 1);
    for (int y = 1; y < h - 1; y++) add(0, y), add(w - 1, y);
    double var = 0;
    for (int i = 0; i < 3; i++) var += sq[i] / n - (sum[i] / n) * (sum[i] / n);
    return float(std::sqrt(std::max(0.0, var / 3)));
}

// Clears the slot background: everything reachable from the edge that stays close to the edge colour.
void keyOut(std::vector<uint8_t>& px, int w, int h) {
    const uint8_t* c = px.data();
    int bg[3] = {c[0], c[1], c[2]};
    auto close = [&](size_t i) {
        return std::abs(px[i * 4] - bg[0]) + std::abs(px[i * 4 + 1] - bg[1]) + std::abs(px[i * 4 + 2] - bg[2]) < 48;
    };
    std::vector<int> todo;
    auto push = [&](int x, int y) {
        size_t i = size_t(y) * w + x;
        if (px[i * 4 + 3] && close(i)) {
            px[i * 4 + 3] = 0;
            todo.push_back(int(i));
        }
    };
    for (int x = 0; x < w; x++) push(x, 0), push(x, h - 1);
    for (int y = 0; y < h; y++) push(0, y), push(w - 1, y);
    while (!todo.empty()) {
        int i = todo.back();
        todo.pop_back();
        int x = i % w, y = i / w;
        if (x > 0) push(x - 1, y);
        if (x < w - 1) push(x + 1, y);
        if (y > 0) push(x, y - 1);
        if (y < h - 1) push(x, y + 1);
    }
}

ID3D11ShaderResourceView* upload(ID3D11Device* dev, const std::vector<uint8_t>& rgba, int w, int h) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = UINT(w), d.Height = UINT(h), d.MipLevels = 1, d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{rgba.data(), UINT(w) * 4, 0};
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(dev->CreateTexture2D(&d, &init, &tex))) return nullptr;
    ID3D11ShaderResourceView* view = nullptr;
    dev->CreateShaderResourceView(tex, nullptr, &view);
    tex->Release();
    return view;
}

void queueStore(int kind, const std::vector<uint8_t>& rgba, int w, int h) {
    std::scoped_lock g(diskLock);
    for (auto& item : diskQueue) {
        if (item.kind == kind) {
            item.w = w;
            item.h = h;
            item.rgba = rgba;
            return;
        }
    }
    diskQueue.push_back({kind, w, h, rgba});
}

void writeStore(const DiskWrite& item) {
    if (item.kind < 0 || size_t(item.kind) >= names.size()) return;
    auto path = fileOf(item.kind);
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    auto tmp = path;
    tmp += L".tmp";
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    uint32_t size[2] = {uint32_t(item.w), uint32_t(item.h)};
    out.write(reinterpret_cast<const char*>(size), sizeof(size));
    out.write(reinterpret_cast<const char*>(item.rgba.data()), std::streamsize(item.rgba.size()));
    out.close();
    if (out) std::filesystem::rename(tmp, path, ec);
    if (!out || ec) std::filesystem::remove(tmp, ec);
}

// The game folder is the one Minecraft.Windows.exe runs from; its vanilla pack holds plain PNG and TGA files.
std::filesystem::path vanillaRoot() {
    std::vector<wchar_t> exe(512, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, exe.data(), DWORD(exe.size()));
        if (!n) return {};
        if (n < exe.size() - 1 || exe.size() >= 32768)
            return std::filesystem::path(exe.data(), exe.data() + n).parent_path() / L"data" / L"resource_packs" / L"vanilla";
        exe.resize(exe.size() * 2, L'\0');
    }
}

bool readVanilla(int kind, std::vector<uint8_t>& rgba, int& w, int& h) {
    if (size_t(kind) >= vanillas.size() || vanillas[size_t(kind)].empty()) return false;
    auto root = vanillaRoot();
    if (root.empty()) return false;
    std::filesystem::path rel(vanillas[size_t(kind)]);
    rel.make_preferred();
    for (const wchar_t* ext : {L".png", L".tga"}) {
        auto path = root / rel;
        path += ext;
        std::error_code ec;
        auto size = std::filesystem::file_size(path, ec);
        if (ec || !size || size > 1024 * 1024) continue;
        std::ifstream in(path, std::ios::binary);
        std::vector<uint8_t> bytes(static_cast<size_t>(size));
        if (!in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(size))) continue;
        auto image = img::decode(bytes);
        if (!image) continue;
        // animated textures are a strip of square frames; the first one is the icon
        int side = std::min(image->width, image->height);
        if (side <= 0 || side > 256) continue;
        w = h = side;
        rgba.resize(size_t(side) * size_t(side) * 4);
        for (int y = 0; y < side; y++)
            std::memcpy(&rgba[size_t(y) * size_t(side) * 4], &image->rgba[size_t(y) * size_t(image->width) * 4], size_t(side) * 4);
        return true;
    }
    return false;
}

// Runs once on Facet's boot thread in install(), so the render thread never reads icon files from disk.
void preloadFromDisk() {
    for (int k = 0; k < int(names.size()); k++) {
        Preload p;
        std::ifstream in(fileOf(k), std::ios::binary);
        uint32_t size[2]{};
        if (in.read(reinterpret_cast<char*>(size), sizeof(size)) && size[0] && size[1] && size[0] <= 256 && size[1] <= 256) {
            std::vector<uint8_t> rgba(size_t(size[0]) * size[1] * 4);
            if (in.read(reinterpret_cast<char*>(rgba.data()), std::streamsize(rgba.size()))) {
                p.w = int(size[0]);
                p.h = int(size[1]);
                p.clean = rgba[3] == 0;
                p.captured = true;
                p.rgba = std::move(rgba);
            }
        }
        if (p.rgba.empty()) readVanilla(k, p.rgba, p.w, p.h);
        preloaded[size_t(k)] = std::move(p);
    }
}

void publish(int kind, ID3D11ShaderResourceView* view, bool captured) {
    std::scoped_lock g(viewLock);
    publishedViews[size_t(kind)] = view;
    publishedCaptured[size_t(kind)] = captured;
}

void restore(ID3D11Device* dev) {
    loaded = true;
    for (int k = 0; k < int(names.size()); k++) {
        Icon& icon = list[size_t(k)];
        const Preload& p = preloaded[size_t(k)];
        updateGameplayWanted(k);
        if (p.rgba.empty() || p.w <= 0 || p.h <= 0) continue;
        icon.view = upload(dev, p.rgba, p.w, p.h);
        if (icon.view && p.captured) {
            icon.clean = p.clean;
            icon.captured = true;
            icon.pixels = p.rgba;
        }
        publish(k, icon.view, icon.captured);
        updateGameplayWanted(k);
    }
}

template <class T>
void drop(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

void releaseAll() {
    {
        std::scoped_lock g(viewLock);
        publishedViews.fill(nullptr);
        publishedCaptured.fill(false);
    }
    for (auto& i : list) {
        drop(i.view);
        drop(i.shot.staging);
        i.shot.pending = false;
        i.captured = false;
        i.pixels.clear();
    }
    loaded = false;
}

// The copy was queued a few frames ago; DO_NOT_WAIT keeps a GPU that is behind from stalling the frame.
void collect(ID3D11Device* dev, ID3D11DeviceContext* ctx, int kind) {
    Icon& icon = list[size_t(kind)];
    Shot& s = icon.shot;
    if (++s.age < 3) return;
    D3D11_MAPPED_SUBRESOURCE m{};
    HRESULT hr = ctx->Map(s.staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING && s.age < 90) return;
    if (SUCCEEDED(hr)) {
        std::vector<uint8_t> rgba;
        bool ok = toRgba(s.format, static_cast<const uint8_t*>(m.pData), m.RowPitch, s.w, s.h, rgba);
        ctx->Unmap(s.staging, 0);
        bool flat = ok && borderNoise(rgba, s.w, s.h) < 10.f;
        if (flat) {
            keyOut(rgba, s.w, s.h);
            size_t solid = 0;
            for (size_t i = 3; i < rgba.size(); i += 4) solid += rgba[i] != 0;
            ok = solid >= 12;
        }
        // Only replace an existing icon with a clean (flat-background) capture, never endlessly churning on
        // translucent hotbar slots where the moving world changes the pixels every frame.
        bool upgrade = flat ? (!icon.clean || rgba != icon.pixels) : !icon.captured;
        if (ok && upgrade) {
            if (auto* view = upload(dev, rgba, s.w, s.h)) {
                ID3D11ShaderResourceView* old = icon.view;
                icon.view = view;
                icon.clean = flat;
                icon.captured = true;
                publish(kind, icon.view, true);
                drop(old);
                // keep preloaded in sync in case the D3D11 device rebuilds mid-session
                preloaded[size_t(kind)] = {rgba, s.w, s.h, true, flat};
                queueStore(kind, rgba, s.w, s.h);
                icon.pixels = std::move(rgba);
            }
        }
    }
    s.pending = false;
    updateGameplayWanted(kind);
}

bool shoot(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Resource* back, int kind, Rect r) {
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(back->QueryInterface(IID_PPV_ARGS(&tex)))) return false;
    D3D11_TEXTURE2D_DESC bd{};
    tex->GetDesc(&bd);
    tex->Release();
    int x0 = std::max(0, r.x), y0 = std::max(0, r.y);
    int x1 = std::min(int(bd.Width), r.x + r.w), y1 = std::min(int(bd.Height), r.y + r.h);
    int w = x1 - x0, h = y1 - y0;
    if (w < 8 || h < 8 || w > 256 || h > 256 || bd.SampleDesc.Count != 1) return false;
    Shot& s = list[size_t(kind)].shot;
    if (s.staging && (s.w != w || s.h != h || s.format != bd.Format)) drop(s.staging);
    if (!s.staging) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = UINT(w), d.Height = UINT(h), d.MipLevels = 1, d.ArraySize = 1;
        d.Format = bd.Format;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev->CreateTexture2D(&d, nullptr, &s.staging))) return false;
    }
    D3D11_BOX box{UINT(x0), UINT(y0), 0, UINT(x1), UINT(y1), 1};
    ctx->CopySubresourceRegion(s.staging, 0, 0, 0, 0, back, 0, &box);
    s.format = bd.Format;
    s.w = w, s.h = h, s.age = 0;
    s.pending = true;
    return true;
}

void frame(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Resource* back) {
    if (!dev) {
        releaseAll();
        return;
    }
    if (!loaded) restore(dev);
    std::array<Rect, maxKinds> localSpotted{};
    {
        std::scoped_lock g(spottedLock);
        localSpotted = spotted;
        spotted.fill({});
    }
    ULONGLONG now = GetTickCount64();
    const bool menu = ui::menuOpen();
    bool attempted = false;
    for (int k = 0; k < int(names.size()); k++) {
        Icon& icon = list[size_t(k)];
        if (icon.shot.pending) {
            collect(dev, ctx, k);
            continue;
        }
        if (!menu && !(gameplayWanted.load(std::memory_order_relaxed) & (1u << k))) continue;
        Rect r = localSpotted[size_t(k)];
        ULONGLONG wait = icon.clean && icon.captured ? refreshMs : icon.captured ? softRetryMs : retryMs;
        if (attempted || !r.w || (icon.taken && now - icon.taken < wait)) continue;
        // Even a failed copy consumes the retry budget: invalid rectangles or formats must not
        // cause an attempted GPU readback every frame.
        attempted = true;
        icon.taken = now;
        if (!menu) ++icon.gameplayAttempts;
        shoot(dev, ctx, back, k, r);
        updateGameplayWanted(k);
    }
}

}

void install(const Kind* kinds, int count) {
    names.clear();
    vanillas.clear();
    for (int i = 0; i < std::min(count, maxKinds); i++) {
        names.emplace_back(kinds[i].key);
        vanillas.emplace_back(kinds[i].vanilla ? kinds[i].vanilla : "");
    }
    preloadFromDisk();
    unsigned wanted = 0;
    for (int k = 0; k < int(names.size()); k++)
        if (!preloaded[size_t(k)].captured) wanted |= 1u << k;
    gameplayWanted.store(wanted, std::memory_order_relaxed);
    dx::onImage(frame);
}

unsigned captureMask() {
    if (ui::menuOpen()) return (1u << names.size()) - 1;
    return gameplayWanted.load(std::memory_order_relaxed);
}

void seen(int kind, float x, float y, float w, float h) {
    if (kind < 0 || kind >= maxKinds) return;
    if (!(captureMask() & (1u << kind))) return;
    std::scoped_lock g(spottedLock);
    spotted[size_t(kind)] = {int(std::lround(x)), int(std::lround(y)), int(std::lround(w)), int(std::lround(h))};
}

void flushDisk() {
    std::vector<DiskWrite> todo;
    {
        std::scoped_lock g(diskLock);
        if (diskQueue.empty()) return;
        todo.swap(diskQueue);
    }
    for (const auto& item : todo) writeStore(item);
}

ImTextureID texture(int kind) {
    if (kind < 0 || kind >= maxKinds) return 0;
    std::scoped_lock g(viewLock);
    return ImTextureID(reinterpret_cast<uintptr_t>(publishedViews[size_t(kind)]));
}

bool fromPack(int kind) {
    if (kind < 0 || kind >= maxKinds) return false;
    std::scoped_lock g(viewLock);
    return publishedCaptured[size_t(kind)];
}

}
