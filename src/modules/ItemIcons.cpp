#include "ItemIcons.hpp"
#include "ItemGlow.hpp"
#include "IconPixels.hpp"
#include "core/Brarchive.hpp"
#include "core/Image.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "hook/Dx.hpp"
#include "hook/Input.hpp"
#include "ui/Theme.hpp"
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
#include <string_view>
#include <unordered_map>
#include <vector>

namespace icons {

namespace {

using px::Picture;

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
std::vector<std::string> tops;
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

// The game folder is the one Minecraft.Windows.exe runs from. Its vanilla packs hold the textures as plain PNG and TGA
// files, or, in the GDK builds, packed per folder (`core/Brarchive`). The versioned packs (vanilla_1.21.0, ...) come
// after `vanilla`, newest first, for textures newer than the base pack.
std::vector<std::filesystem::path> packRoots() {
    std::vector<wchar_t> exe(512, L'\0');
    std::filesystem::path folder;
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, exe.data(), DWORD(exe.size()));
        if (!n) return {};
        if (n < exe.size() - 1 || exe.size() >= 32768) {
            folder = std::filesystem::path(exe.data(), exe.data() + n).parent_path() / L"data" / L"resource_packs";
            break;
        }
        exe.resize(exe.size() * 2, L'\0');
    }
    std::vector<std::filesystem::path> roots{folder / L"vanilla"};
    std::vector<std::pair<std::vector<int>, std::filesystem::path>> versioned;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::wstring name = it->path().filename().wstring();
        if (name.rfind(L"vanilla_", 0) != 0 || !it->is_directory(ec)) continue;
        std::vector<int> v;
        for (size_t at = 8; at < name.size();) {
            size_t dot = name.find(L'.', at);
            std::wstring part = name.substr(at, dot == std::wstring::npos ? std::wstring::npos : dot - at);
            if (part.empty() || part.find_first_not_of(L"0123456789") != std::wstring::npos) {
                v.clear();
                break;
            }
            v.push_back(std::stoi(part));
            if (dot == std::wstring::npos) break;
            at = dot + 1;
        }
        if (!v.empty()) versioned.emplace_back(std::move(v), it->path());
    }
    std::sort(versioned.begin(), versioned.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (auto& [v, path] : versioned) roots.push_back(path);
    return roots;
}

std::vector<uint8_t> fromFolder(const std::filesystem::path& root, const std::filesystem::path& rel) {
    std::error_code ec;
    auto path = root / rel;
    auto size = std::filesystem::file_size(path, ec);
    if (ec || !size || size > 1024 * 1024) return {};
    std::ifstream in(path, std::ios::binary);
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(size))) return {};
    return bytes;
}

std::vector<std::filesystem::path> roots;
std::mutex rootsLock;

// Dynamic string-keyed item icon cache (up to 192 entries) for ArmorHUD, Durability Warning and Inventory HUD.
struct DynDecoded {
    std::string id;
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    bool ok = false;
};
struct DynGpu {
    ID3D11ShaderResourceView* view = nullptr;
    bool pending = false;
    bool missing = false;
};
std::mutex dynLock;
std::vector<std::string> dynWanted;
std::vector<DynDecoded> dynReady;
std::unordered_map<std::string, DynGpu> dynCache;
ID3D11Device* dynDevice = nullptr;

// Maps Bedrock item IDs (without "minecraft:") whose texture filename differs from their registry id.
std::string resolveTexturePath(std::string_view shortId, std::string& topOut) {
    topOut.clear();
    if (shortId == "totem_of_undying") return "textures/items/totem";
    if (shortId == "golden_apple" || shortId == "enchanted_golden_apple") return "textures/items/apple_golden";
    if (shortId == "firework_rocket") return "textures/items/fireworks";
    if (shortId == "bow") return "textures/items/bow_standby";
    if (shortId == "crossbow") return "textures/items/crossbow_standby";
    if (shortId == "turtle_helmet") return "textures/items/turtle_helmet";
    if (shortId == "wooden_sword") return "textures/items/wood_sword";
    if (shortId == "wooden_pickaxe") return "textures/items/wood_pickaxe";
    if (shortId == "wooden_axe") return "textures/items/wood_axe";
    if (shortId == "wooden_shovel") return "textures/items/wood_shovel";
    if (shortId == "wooden_hoe") return "textures/items/wood_hoe";
    if (shortId == "golden_sword") return "textures/items/gold_sword";
    if (shortId == "golden_pickaxe") return "textures/items/gold_pickaxe";
    if (shortId == "golden_axe") return "textures/items/gold_axe";
    if (shortId == "golden_shovel") return "textures/items/gold_shovel";
    if (shortId == "golden_hoe") return "textures/items/gold_hoe";
    if (shortId == "golden_helmet") return "textures/items/gold_helmet";
    if (shortId == "golden_chestplate") return "textures/items/gold_chestplate";
    if (shortId == "golden_leggings") return "textures/items/gold_leggings";
    if (shortId == "golden_boots") return "textures/items/gold_boots";
    if (shortId == "golden_carrot") return "textures/items/carrot_golden";
    if (shortId == "beef") return "textures/items/beef_raw";
    if (shortId == "mutton") return "textures/items/mutton_raw";
    if (shortId == "chicken") return "textures/items/chicken_raw";
    if (shortId == "porkchop") return "textures/items/porkchop_raw";
    if (shortId == "cooked_beef") return "textures/items/beef_cooked";
    if (shortId == "cooked_porkchop") return "textures/items/porkchop_cooked";
    if (shortId == "cooked_chicken") return "textures/items/chicken_cooked";
    if (shortId == "cooked_mutton") return "textures/items/mutton_cooked";
    if (shortId == "potion" || shortId == "splash_potion" || shortId == "lingering_potion") return "textures/items/potion_bottle_drinkable";
    if (shortId.ends_with("_wool")) {
        auto color = shortId.substr(0, shortId.size() - 5);
        topOut = "textures/blocks/wool_colored_" + std::string(color == "light_gray" ? "silver" : color);
        return topOut;
    }
    if (shortId == "respawn_anchor") {
        topOut = "textures/blocks/respawn_anchor_top_off";
        return "textures/blocks/respawn_anchor_side0";
    }
    if (shortId == "obsidian" || shortId == "glowstone" || shortId == "cobblestone" || shortId == "crying_obsidian" ||
        shortId == "tnt" || shortId == "ancient_debris" || shortId == "netherrack" || shortId == "end_stone") {
        topOut = "textures/blocks/" + std::string(shortId);
        return topOut;
    }
    if (shortId == "web" || shortId == "cobweb") return "textures/blocks/web";
    return "textures/items/" + std::string(shortId);
}

// the texture as a square; an animated one is a strip of square frames and its first frame is the icon
bool readTexture(const std::string& name, Picture& out) {
    if (name.empty()) return false;
    for (const auto& root : roots) {
        for (const char* ext : {".png", ".tga"}) {
            std::filesystem::path rel(name + ext);
            std::vector<uint8_t> bytes = fromFolder(root, rel);
            if (bytes.empty())
                bytes = brarchive::file(root / L"__brarchive" / (rel.parent_path().wstring() + L".brarchive"), rel.filename().string());
            if (bytes.empty()) continue;
            auto image = img::decode(bytes);
            if (!image) continue;
            int side = std::min(image->width, image->height);
            if (side <= 0 || side > 256) continue;
            out.w = out.h = side;
            out.rgba.resize(size_t(side) * size_t(side) * 4);
            for (int y = 0; y < side; y++)
                std::memcpy(&out.rgba[size_t(y) * size_t(side) * 4], &image->rgba[size_t(y) * size_t(image->width) * 4],
                            size_t(side) * 4);
            return true;
        }
    }
    return false;
}

bool readVanilla(int kind, std::vector<uint8_t>& rgba, int& w, int& h) {
    if (size_t(kind) >= vanillas.size()) return false;
    Picture face;
    if (!readTexture(vanillas[size_t(kind)], face)) return false;
    if (!tops[size_t(kind)].empty()) {
        Picture top;
        if (!readTexture(tops[size_t(kind)], top)) return false;
        face = px::cube(top, face);
    }
    rgba = std::move(face.rgba);
    w = face.w, h = face.h;
    return true;
}

// Runs once on Facet's boot thread in install(), so the render thread never reads icon files from disk.
void preloadFromDisk() {
    roots = packRoots();
    int kept = 0, dropped = 0, game = 0;
    for (int k = 0; k < int(names.size()); k++) {
        Preload p;
        bool stale = false;
        {
            std::ifstream in(fileOf(k), std::ios::binary);
            uint32_t size[2]{};
            if (in.read(reinterpret_cast<char*>(size), sizeof(size)) && size[0] && size[1] && size[0] <= 256 && size[1] <= 256) {
                std::vector<uint8_t> rgba(size_t(size[0]) * size[1] * 4);
                if (in.read(reinterpret_cast<char*>(rgba.data()), std::streamsize(rgba.size()))) {
                    // copies of earlier builds were kept without these checks
                    int w = int(size[0]), h = int(size[1]);
                    if (rgba[3] == 0) px::peel(rgba, w, h);
                    if (rgba[3] == 0 && px::whole(rgba, w, h)) {
                        p.w = w, p.h = h;
                        p.clean = p.captured = true;
                        p.rgba = std::move(rgba);
                        kept++;
                    } else {
                        stale = true;
                    }
                }
            }
        }
        if (stale) {
            std::error_code ec;
            std::filesystem::remove(fileOf(k), ec);
            dropped++;
        }
        if (p.rgba.empty() && readVanilla(k, p.rgba, p.w, p.h)) game++;
        preloaded[size_t(k)] = std::move(p);
    }
    // Keep brarchive index available for lazy dynamic icons (ArmorHUD, Durability Warning, Inventory HUD).
    logger::info("item icons: {} of {} from the game's own textures, {} kept from the screen{}", game, int(names.size()),
                 kept, dropped ? std::format(", {} broken copies dropped", dropped) : std::string());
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
    for (auto& [k, e] : dynCache) drop(e.view);
    dynCache.clear();
    dynDevice = nullptr;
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
        // Only a slot on a flat background (an inventory or chest screen) gives a clean icon; one over the world
        // (the hotbar) would keep the world in it.
        bool flat = ok && px::borderNoise(rgba, s.w, s.h) < 10.f;
        if (flat) {
            px::keyOut(rgba, s.w, s.h);
            px::peel(rgba, s.w, s.h);
        }
        if (flat && px::whole(rgba, s.w, s.h) && rgba != icon.pixels) {
            if (auto* view = upload(dev, rgba, s.w, s.h)) {
                ID3D11ShaderResourceView* old = icon.view;
                icon.view = view;
                icon.clean = true;
                icon.captured = true;
                publish(kind, icon.view, true);
                drop(old);
                // keep preloaded in sync in case the D3D11 device rebuilds mid-session
                preloaded[size_t(kind)] = {rgba, s.w, s.h, true, true};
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
    // a slot partly off the screen would give a cut-off icon
    if (r.x < 0 || r.y < 0 || r.x + r.w > int(bd.Width) || r.y + r.h > int(bd.Height)) return false;
    int x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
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

// A slot under the mouse has the game's hover frame drawn over it, so it waits until the mouse moves on.
bool pointedAt(const Rect& r) {
    HWND w = dx::window();
    POINT p{};
    {
        input::Ours ours;
        if (!w || !GetCursorPos(&p)) return false;
    }
    if (!ScreenToClient(w, &p)) return false;
    int pad = std::max(2, r.w / 8);
    return p.x >= r.x - pad && p.y >= r.y - pad && p.x < r.x + r.w + pad && p.y < r.y + r.h + pad;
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
        if (attempted || !r.w || (icon.taken && now - icon.taken < wait) || pointedAt(r)) continue;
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
    tops.clear();
    for (int i = 0; i < std::min(count, maxKinds); i++) {
        names.emplace_back(kinds[i].key);
        vanillas.emplace_back(kinds[i].vanilla ? kinds[i].vanilla : "");
        tops.emplace_back(kinds[i].top ? kinds[i].top : "");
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
        todo.swap(diskQueue);
    }
    for (const auto& item : todo) writeStore(item);

    // Decode any newly requested dynamic item icons on the worker thread (zero stalls on Present).
    std::vector<std::string> reqs;
    {
        std::scoped_lock g(dynLock);
        reqs.swap(dynWanted);
    }
    if (reqs.empty()) return;
    {
        std::scoped_lock rg(rootsLock);
        if (roots.empty()) roots = packRoots();
    }
    std::vector<DynDecoded> done;
    done.reserve(reqs.size());
    for (const auto& id : reqs) {
        std::string_view sv = id;
        if (sv.starts_with("minecraft:")) sv.remove_prefix(10);
        std::string top;
        std::string primary = resolveTexturePath(sv, top);
        Picture face;
        bool ok = readTexture(primary, face);
        if (ok && !top.empty()) {
            Picture topPic;
            if (readTexture(top, topPic)) face = px::cube(topPic, face);
        }
        if (!ok && primary.starts_with("textures/items/")) {
            Picture blk;
            if (readTexture("textures/blocks/" + std::string(sv), blk)) {
                face = px::cube(blk, blk);
                ok = true;
            }
        }
        done.push_back({id, ok ? std::move(face.rgba) : std::vector<uint8_t>{}, ok ? face.w : 0, ok ? face.h : 0, ok});
    }
    std::scoped_lock g(dynLock);
    for (auto& d : done) dynReady.push_back(std::move(d));
}

ImTextureID byId(std::string_view itemId) {
    if (itemId.empty() || itemId == "minecraft:air") return 0;
    ID3D11Device* dev = ui::device();
    if (!dev) return 0;
    if (dynDevice != dev) {
        for (auto& [k, e] : dynCache) drop(e.view);
        dynCache.clear();
        dynDevice = dev;
    }
    // Upload any icons the worker thread finished decoding
    std::vector<DynDecoded> readyBatch;
    {
        std::scoped_lock g(dynLock);
        if (!dynReady.empty()) readyBatch.swap(dynReady);
    }
    for (auto& d : readyBatch) {
        auto& entry = dynCache[d.id];
        entry.pending = false;
        if (d.ok && !d.rgba.empty() && d.w > 0 && d.h > 0) {
            drop(entry.view);
            entry.view = upload(dev, d.rgba, d.w, d.h);
            entry.missing = entry.view == nullptr;
        } else {
            entry.missing = true;
        }
    }
    if (int kind = ItemGlow::iconKind(itemId); kind >= 0)
        if (auto tex = texture(kind)) return tex;
    std::string key(itemId);
    auto it = dynCache.find(key);
    if (it != dynCache.end()) {
        return it->second.view ? ImTextureID(reinterpret_cast<uintptr_t>(it->second.view)) : 0;
    }
    if (dynCache.size() >= 192) {
        // Evict one old entry to keep GPU memory bounded
        auto victim = dynCache.begin();
        drop(victim->second.view);
        dynCache.erase(victim);
    }
    dynCache[key] = {nullptr, true, false};
    {
        std::scoped_lock g(dynLock);
        if (dynWanted.size() < 64) dynWanted.push_back(std::move(key));
        else dynCache.erase(key); // retry next frame instead of staying pending forever
    }
    return 0;
}

void drawById(ImDrawList* d, std::string_view itemId, ImVec2 a, float side, float alpha) {
    ImVec2 b{a.x + side, a.y + side};
    if (ImTextureID tex = byId(itemId)) {
        theme::pixelImage(d, tex, a, b, std::clamp(alpha, 0.f, 1.f));
        return;
    }
    auto shade = [&](unsigned rgb, float opacity) {
        return IM_COL32(rgb >> 16 & 0xFF, rgb >> 8 & 0xFF, rgb & 0xFF, int(255.f * std::clamp(opacity * alpha, 0.f, 1.f)));
    };
    float px = std::max(1.f, std::round(side / 16.f));
    d->AddRectFilled(a, b, shade(0x8B8B8B, 0.42f));
    d->AddRectFilled(a, {b.x - px, a.y + px}, shade(0x373737, 0.85f));
    d->AddRectFilled({a.x, a.y + px}, {a.x + px, b.y - px}, shade(0x373737, 0.85f));
    d->AddRectFilled({a.x + px, b.y - px}, b, shade(0xFFFFFF, 0.45f));
    d->AddRectFilled({b.x - px, a.y + px}, {b.x, b.y - px}, shade(0xFFFFFF, 0.45f));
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

void draw(ImDrawList* d, int kind, ImVec2 a, float side, float alpha) {
    ImVec2 b{a.x + side, a.y + side};
    auto shade = [&](unsigned rgb, float opacity) {
        return IM_COL32(rgb >> 16 & 0xFF, rgb >> 8 & 0xFF, rgb & 0xFF, int(255.f * std::clamp(opacity * alpha, 0.f, 1.f)));
    };
    // point sampled like the game's own slots, so a 16 px texture stays sharp at any size
    if (ImTextureID tex = texture(kind)) {
        theme::pixelImage(d, tex, a, b, std::clamp(alpha, 0.f, 1.f));
        return;
    }
    // the game's slot: dark top and left edge, light bottom and right edge
    float px = std::max(1.f, std::round(side / 16.f));
    d->AddRectFilled(a, b, shade(0x8B8B8B, 0.5f));
    d->AddRectFilled(a, {b.x - px, a.y + px}, shade(0x373737, 0.9f));
    d->AddRectFilled({a.x, a.y + px}, {a.x + px, b.y - px}, shade(0x373737, 0.9f));
    d->AddRectFilled({a.x + px, b.y - px}, b, shade(0xFFFFFF, 0.55f));
    d->AddRectFilled({b.x - px, a.y + px}, {b.x, b.y - px}, shade(0xFFFFFF, 0.55f));
}

}
