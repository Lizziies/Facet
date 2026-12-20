#include "Crosshair.hpp"
#include "core/Client.hpp"
#include "core/Guard.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "game/Gui.hpp"
#include "game/Memory.hpp"
#include "game/Options.hpp"
#include "game/RenderHooks.hpp"
#include "game/World.hpp"
#include "hook/Dx.hpp"
#include "hook/Hook.hpp"
#include "hook/Input.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <d3d11.h>
#include <imgui_impl_dx11.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <utility>

using namespace xhair;

namespace {

using Style = Crosshair::Style;
using Frame = Crosshair::Frame;
constexpr int cells = Crosshair::cells;

// the first six keep their numbers from older configs
constexpr theme::Swatch palette[] = {
    {"White", 0xFFFFFF}, {"Pink", 0xF28DB2}, {"Purple", 0xB79CFF}, {"Green", 0x6EE38F}, {"Red", 0xFF5A6E},
    {"Yellow", 0xFFD84D}, {"Blue", 0x3BA6ED}, {"Cyan", 0x5CE1E6}, {"Orange", 0xFF9F43}, {"Black", 0x0B0A0C},
};
constexpr int paletteSize = int(std::size(palette));
constexpr const char* shapeNames[] = {"Cross", "Dot", "Circle", "Cross + Dot", "T", "Heart", "Square", "Diamond", "Triangle",
                                      "Pixel art", "PNG image", "X", "Star", "Sparkle", "Flower", "Chevron", "Brackets",
                                      "Corners", "Scope", "Hexagon", "Crystal", "Moon", "Split circle", "Bow", "Dot ring"};
static_assert(std::size(shapeNames) == ShapeCount);
// the order the shape tiles show in: the plain ones first, pixel art and PNG last
constexpr int shapeOrder[] = {Cross, CrossDot, Tee, Ex, Dot, Circle, Scope, Arcs, Dots, Chevron, Brackets, Corners, Square,
                              Diamond, Triangle, Hexagon, Heart, Star, Sparkle, Flower, Crystal, Moon, Bow, Pixels, Picture};
static_assert(std::size(shapeOrder) == ShapeCount);
// the colours a player picks, each from the palette or the custom swatch after it
constexpr int Style::*roles[] = {&Style::color, &Style::second, &Style::outlineColor, &Style::targetColor, &Style::dotColor,
                                 &Style::glowColor};
constexpr const char* roleKeys[] = {"color", "second", "outlineColor", "targetColor", "dotColor", "glowColor"};
enum Role { MainRole, SecondRole, OutlineRole, TargetRole, DotRole, GlowRole };
constexpr const char* styleNames[] = {"Classic", "Competitive", "Pro dot", "Sniper", "Love", "Sakura", "Crystal", "Starlight", "Minimal"};
constexpr const char* armNames[] = {"All four", "No top", "No bottom", "Sideways", "Up and down"};
constexpr int armMasks[] = {15, 14, 11, 10, 5};
constexpr const char* dotNames[] = {"Round", "Square"};
constexpr const char* brushNames[] = {"Main color", "Second color", "Black"};
constexpr const char* presetNames[] = {"Cross", "Plus", "Ring", "Heart", "X"};
constexpr const char* editNames[] = {"Clear", "Mirror", "Up", "Down", "Left", "Right"};
constexpr const char* shareNames[] = {"Copy code", "Paste code", "Save as PNG"};
constexpr const char* folderNames[] = {"Open folder"};
// the hit result is read once per tick; older than this means no tick came
constexpr ULONGLONG staleMs = 300;
constexpr int maxPicture = 64;
constexpr size_t maxPictureBytes = 256 * 1024;
constexpr size_t maxSaved = 48;
// Monchi's share code, so a crosshair drawn there pastes here
constexpr std::string_view codePrefix = "MCH1-";
constexpr float degree = 0.0174532925f;

struct Rect {
    int x, y, w, h;
};

// HudCursorRenderer::render, slot 16 of its vtable (1.26.65: +0x57341c0), with the same arguments as
// InventoryItemRenderer::render. It checks camera, HUD and game mode, then draws the crosshair texture through
// drawTextureRect (+0x24e4820) into a rect in GUI units, centred on the screen.
using RenderFn = void (*)(void*, void*, void*, void*, int, void*);
using DrawFn = void (*)(void*, void*, void*, const Rect*, void*);
RenderFn originalRender = nullptr;
DrawFn originalDraw = nullptr;
bool renderHooked = false;
bool drawHooked = false;
std::atomic<Crosshair*> owner{nullptr};
// the render context while the game's crosshair render runs with ours on; the draw inside it is skipped
thread_local uintptr_t replacing = 0;

ImVec2 centreOf(const Rect* rect) {
    Rect r{};
    float s = gui::scale(replacing);
    if (s <= 0.f || !mem::read(uintptr_t(rect), r) || r.w <= 0 || r.h <= 0 || r.w > 256 || r.h > 256) return {};
    return {(float(r.x) + float(r.w) * 0.5f) * s, (float(r.y) + float(r.h) * 0.5f) * s};
}

void render(void* self, void* ctx, void* client, void* control, int pass, void* clip) {
    hook::Active active;
    gameopts::seeClient(uintptr_t(client));
    if (renderhooks::blockHitHidesCrosshair()) return;
    Crosshair* x = owner.load();
    if (!x || !x->enabled()) return originalRender(self, ctx, client, control, pass, clip);
    if (!drawHooked) {
        guard::call("crosshair", [&] { x->seen({}); });
        return;
    }
    struct Scope {
        uintptr_t prev;
        explicit Scope(uintptr_t next) : prev(replacing) { replacing = next; }
        ~Scope() { replacing = prev; }
    } scope{uintptr_t(ctx)};
    originalRender(self, ctx, client, control, pass, clip);
}

void draw(void* self, void* screen, void* texture, const Rect* rect, void* material) {
    hook::Active active;
    if (!replacing) return originalDraw(self, screen, texture, rect, material);
    guard::call("crosshair", [&] {
        if (Crosshair* x = owner.load()) x->seen(centreOf(rect));
    });
}

void install() {
    uintptr_t target = sigs::address("HudCursorRenderer::render");
    if (!target) {
        logger::warn("crosshair: signature HudCursorRenderer::render missing, module stays grey");
        return;
    }
    uintptr_t helper = sigs::address("drawTextureRect");
    if (helper)
        drawHooked = hook::create("drawTextureRect", reinterpret_cast<void*>(helper), draw, &originalDraw);
    else
        logger::warn("crosshair: signature drawTextureRect missing, the game's own crosshair checks are skipped");
    renderHooked = hook::create("HudCursorRenderer::render", reinterpret_cast<void*>(target), render, &originalRender);
    if (!renderHooked && drawHooked) {
        hook::remove(reinterpret_cast<void*>(helper));
        drawHooked = false;
    }
    if (renderHooked) logger::info("crosshair hook created");
}

// Cached per-device GPU resources (blend state for invert mode + active PNG crosshair texture), released on device reset/unload.
ID3D11Device* gpuDevice = nullptr;
ID3D11BlendState* invertState = nullptr;
ID3D11ShaderResourceView* picSrv = nullptr;
const img::Image* picSrvSource = nullptr;

void releaseGpu() {
    if (invertState) invertState->Release();
    if (picSrv) picSrv->Release();
    invertState = nullptr;
    picSrv = nullptr;
    picSrvSource = nullptr;
    gpuDevice = nullptr;
}

void ensureGpuDevice(ID3D11Device* dev) {
    if (dev != gpuDevice) {
        releaseGpu();
        gpuDevice = dev;
    }
}

ImTextureID pictureTexture(const img::Image* pic) {
    if (!pic || pic->width <= 0 || pic->height <= 0 || pic->rgba.size() < size_t(pic->width) * size_t(pic->height) * 4) return 0;
    ID3D11Device* dev = ui::device();
    if (!dev) return 0;
    ensureGpuDevice(dev);
    if (picSrv && picSrvSource == pic) return ImTextureID(reinterpret_cast<uintptr_t>(picSrv));
    if (picSrv) {
        picSrv->Release();
        picSrv = nullptr;
    }
    picSrvSource = pic;
    D3D11_TEXTURE2D_DESC d{};
    d.Width = UINT(pic->width), d.Height = UINT(pic->height), d.MipLevels = 1, d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{pic->rgba.data(), UINT(pic->width) * 4, 0};
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(dev->CreateTexture2D(&d, &init, &tex))) return 0;
    dev->CreateShaderResourceView(tex, nullptr, &picSrv);
    tex->Release();
    return ImTextureID(reinterpret_cast<uintptr_t>(picSrv));
}

// Inverts what lies under the crosshair like the game's own: src * (1 - dst) + dst * (1 - src). Cached once per
// D3D11 device so invert mode never creates/destroys a blend state on every frame.
void invertOn(const ImDrawList*, const ImDrawCmd*) {
    auto* rs = static_cast<ImGui_ImplDX11_RenderState*>(ImGui::GetPlatformIO().Renderer_RenderState);
    if (!rs || !rs->Device || !rs->DeviceContext) return;
    ensureGpuDevice(rs->Device);
    if (!invertState) {
        D3D11_BLEND_DESC desc{};
        auto& rt = desc.RenderTarget[0];
        rt.BlendEnable = TRUE;
        rt.SrcBlend = D3D11_BLEND_INV_DEST_COLOR;
        rt.DestBlend = D3D11_BLEND_INV_SRC_COLOR;
        rt.BlendOp = D3D11_BLEND_OP_ADD;
        rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
        rt.DestBlendAlpha = D3D11_BLEND_ONE;
        rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(rs->Device->CreateBlendState(&desc, &invertState))) return;
    }
    const float factor[4]{};
    rs->DeviceContext->OMSetBlendState(invertState, factor, 0xFFFFFFFF);
}

ImVec4 rgbOf(unsigned rgb) {
    return {float((rgb >> 16) & 255) / 255.f, float((rgb >> 8) & 255) / 255.f, float(rgb & 255) / 255.f, 1.f};
}

ImVec4 mix(ImVec4 a, ImVec4 b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
}

ImU32 shade(ImVec4 c, float alpha) { return ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, std::clamp(alpha, 0.f, 1.f))); }

ImVec4 rainbow(float speed) {
    float r, g, b;
    ImGui::ColorConvertHSVtoRGB(std::fmod(float(ImGui::GetTime()) * speed * 0.2f, 1.f), 0.55f, 1.f, r, g, b);
    return {r, g, b, 1.f};
}

float approach(float from, float to, float step) { return from < to ? std::min(to, from + step) : std::max(to, from - step); }

float ease(float from, float to, float rate, float dt) { return to + (from - to) * std::exp(-rate * dt); }

float smooth(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

bool held(int vk) {
    input::Ours ours;
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

// shapes the vector drawing makes; pixel art and pictures keep their own pixels
bool drawn(int shape) { return shape != Pixels && shape != Picture; }

// a centre dot can go on top of these
bool dotted(int shape) { return drawn(shape) && shape != Dot && shape != CrossDot; }

bool invertible(int shape) { return shape != Picture; }

// One rect per run in the layer's colour, its alpha scaled by the run's coverage. Plain rects carry no antialiased
// fringe, so each pixel gets exactly the coverage the shape computed for it.
void emit(ImDrawList* d, const std::vector<xhair::Run>& runs, ImVec2 o, const std::array<ImU32, xhair::LayerCount>& colors) {
    for (const xhair::Run& r : runs) {
        ImU32 c = colors[r.layer];
        unsigned a = (c >> IM_COL32_A_SHIFT) & 255;
        a = (a * r.alpha + 127) / 255;
        if (!a) continue;
        d->AddRectFilled({o.x + float(r.x0), o.y + float(r.y0)}, {o.x + float(r.x1), o.y + float(r.y1)},
                         (c & ~IM_COL32_A_MASK) | ImU32(a) << IM_COL32_A_SHIFT);
    }
}

// for the invert blend, which ignores alpha: the coverage goes into the grey level instead
void emitGrey(ImDrawList* d, const std::vector<xhair::Run>& runs, ImVec2 o, float strength) {
    for (const xhair::Run& r : runs) {
        if (r.layer != xhair::FillLayer && r.layer != xhair::OuterLayer && r.layer != xhair::DotLayer) continue;
        int g = int(strength * float(r.alpha) + 0.5f);
        if (g <= 0) continue;
        d->AddRectFilled({o.x + float(r.x0), o.y + float(r.y0)}, {o.x + float(r.x1), o.y + float(r.y1)}, IM_COL32(g, g, g, 255));
    }
}

// turns points around the crosshair's centre
struct Pen {
    ImDrawList* d;
    ImVec2 c;
    float sin = 0.f, cos = 1.f;

    ImVec2 at(ImVec2 p) const {
        float x = p.x - c.x, y = p.y - c.y;
        return {c.x + x * cos - y * sin, c.y + x * sin + y * cos};
    }

    void rect(float x0, float y0, float x1, float y1, ImU32 color) const {
        if (sin == 0.f && cos == 1.f) return d->AddRectFilled({x0, y0}, {x1, y1}, color);
        ImVec2 q[4] = {at({x0, y0}), at({x1, y0}), at({x1, y1}), at({x0, y1})};
        d->AddConvexPolyFilled(q, 4, color);
    }
};

// Calls paint once per run of equal values in a row (merged: of set values), 0 being empty. A crosshair is
// mostly lines, so that is a handful of rects instead of one per pixel.
template <class At, class Paint>
void runs(int w, int h, At at, Paint paint, bool merged) {
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w;) {
            uint32_t v = at(x, y);
            int end = x + 1;
            while (end < w && (merged ? (at(end, y) != 0) == (v != 0) : at(end, y) == v)) end++;
            if (v) paint(x, end, y, v);
            x = end;
        }
}

// Pixel art and pictures: the outline under the whole shape first, then the fill. Turned, the rects lose their
// antialiased edges, or every seam between two of them would show.
template <class At, class ColorOf>
void pixels(const Pen& pen, ImVec2 origin, float px, int w, int h, float edge, ImU32 dark, At at, ColorOf colorOf) {
    ImDrawListFlags flags = pen.d->Flags;
    pen.d->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    auto box = [&](int x0, int x1, int y, float grow, ImU32 color) {
        pen.rect(origin.x + float(x0) * px - grow, origin.y + float(y) * px - grow, origin.x + float(x1) * px + grow,
                 origin.y + float(y + 1) * px + grow, color);
    };
    if (edge > 0.f) runs(w, h, at, [&](int x0, int x1, int y, uint32_t) { box(x0, x1, y, edge, dark); }, true);
    runs(w, h, at, [&](int x0, int x1, int y, uint32_t v) { box(x0, x1, y, 0.f, colorOf(v)); }, false);
    pen.d->Flags = flags;
}

uint32_t texel(const img::Image& img, int x, int y) {
    const uint8_t* p = &img.rgba[(size_t(y) * size_t(img.width) + size_t(x)) * 4];
    if (p[3] < 8) return 0;
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

// the top left corner of a block `w` pixels wide around a centre, on whole pixels and as close to centred as the
// pixel grid allows
float corner(float centre, float w) { return xhair::pivot(centre, int(std::round(w)) % 2 == 1) - w * 0.5f; }

void drawGrid(const Pen& pen, const Style& st, const Frame& f, bool exact) {
    if (st.grid.size() != size_t(cells * cells)) return;
    float cs = float(st.cell) * f.k * (1.f + f.spread * 0.05f);
    if (exact) cs = std::max(1.f, std::round(cs));
    float side = cs * float(cells), edge = f.outline ? std::max(1.f, std::round(float(st.outlineWidth) * f.k)) : 0.f;
    ImVec2 origin{f.centre.x - side * 0.5f, f.centre.y - side * 0.5f};
    if (exact) origin = {corner(f.centre.x, side), corner(f.centre.y, side)};
    ImU32 black = f.black ? f.black : theme::rgba(0x000000, f.alpha * 0.9f);
    pixels(pen, origin, cs, cells, cells, edge, f.dark, [&](int x, int y) { return uint32_t(st.grid[size_t(y * cells + x)] - '0'); },
           [&](uint32_t v) { return v == 2 ? f.second : v == 3 ? black : f.color; });
}

void drawPicture(const Pen& pen, const Style& st, const Frame& f, const img::Image* pic, bool exact) {
    if (!pic || pic->width <= 0 || pic->height <= 0) return;
    float px = st.imageScale * f.k * (1.f + f.spread * 0.05f);
    if (exact && px >= 1.f) px = std::round(px);
    float edge = f.outline ? std::max(1.f, std::round(float(st.outlineWidth) * f.k)) : 0.f;
    float w = float(pic->width) * px, h = float(pic->height) * px;
    ImVec2 origin{f.centre.x - w * 0.5f, f.centre.y - h * 0.5f};
    if (exact) origin = {std::floor(corner(f.centre.x, w)), std::floor(corner(f.centre.y, h))};
    if (edge <= 0.f) {
        if (ImTextureID tex = pictureTexture(pic)) {
            if (!st.tint && pen.sin == 0.f && pen.cos == 1.f) {
                theme::pixelImage(pen.d, tex, origin, {origin.x + w, origin.y + h}, f.alpha);
                return;
            }
            ImU32 col = st.tint ? f.color : theme::rgba(0xFFFFFF, f.alpha * ImGui::GetStyle().Alpha);
            pen.d->AddImageQuad(tex, pen.at(origin), pen.at({origin.x + w, origin.y}), pen.at({origin.x + w, origin.y + h}),
                                pen.at({origin.x, origin.y + h}), {0.f, 0.f}, {1.f, 0.f}, {1.f, 1.f}, {0.f, 1.f}, col);
            return;
        }
    }
    ImVec4 tint = st.tint ? ImGui::ColorConvertU32ToFloat4(f.color) : ImVec4(1.f, 1.f, 1.f, f.alpha * ImGui::GetStyle().Alpha);
    pixels(pen, origin, px, pic->width, pic->height, edge, f.dark, [&](int x, int y) { return texel(*pic, x, y); },
           [&](uint32_t c) {
               return ImGui::ColorConvertFloat4ToU32({float(c & 255) / 255.f * tint.x, float((c >> 8) & 255) / 255.f * tint.y,
                                                      float((c >> 16) & 255) / 255.f * tint.z, float(c >> 24) / 255.f * tint.w});
           });
}

// pixel art and pictures; every other shape is a distance field (CrosshairShape)
void drawPixels(ImDrawList* d, const Style& st, const Frame& f, const img::Image* pic) {
    bool turned = f.angle != 0.f;
    Pen pen{d, f.centre, std::sin(f.angle), std::cos(f.angle)};
    if (st.shape == Pixels) drawGrid(pen, st, f, !turned);
    else drawPicture(pen, st, f, pic, !turned);
}

void thumb(ImDrawList* d, const img::Image& img, ImVec2 c, float side) {
    if (img.width <= 0 || img.height <= 0) return;
    float px = side / float(std::max(img.width, img.height));
    if (px >= 1.f) px = std::floor(px);
    ImVec2 origin{std::floor(c.x - float(img.width) * px * 0.5f), std::floor(c.y - float(img.height) * px * 0.5f)};
    runs(img.width, img.height, [&](int x, int y) { return texel(img, x, y); },
         [&](int x0, int x1, int y, uint32_t v) {
             ImU32 color = theme::rgba((v & 255) << 16 | ((v >> 8) & 255) << 8 | ((v >> 16) & 255), float(v >> 24) / 255.f);
             d->AddRectFilled({origin.x + float(x0) * px, origin.y + float(y) * px}, {origin.x + float(x1) * px, origin.y + float(y + 1) * px}, color);
         },
         false);
}

std::string preset(int kind) {
    std::string g(size_t(cells * cells), '0');
    auto set = [&](int x, int y, char v = '1') {
        if (x >= 0 && y >= 0 && x < cells && y < cells) g[size_t(y * cells + x)] = v;
    };
    int m = cells / 2;
    switch (kind) {
    case 0:
        for (int i = 2; i <= 5; i++) {
            set(m - i, m);
            set(m + i, m);
            set(m, m - i);
            set(m, m + i);
        }
        break;
    case 1:
        set(m, m);
        set(m - 1, m);
        set(m + 1, m);
        set(m, m - 1);
        set(m, m + 1);
        break;
    case 2:
        for (int i = 0; i < 360; i += 15)
            set(m + int(std::lround(5.f * std::cos(float(i) * degree))), m + int(std::lround(5.f * std::sin(float(i) * degree))));
        set(m, m, '2');
        break;
    case 3: {
        static const char* rows[7] = {".##.##.", "#######", "#######", ".#####.", "..###..", "...#...", "......."};
        for (int y = 0; y < 7; y++)
            for (int x = 0; x < 7; x++)
                if (rows[y][x] == '#') set(m - 3 + x, m - 3 + y, y < 2 ? '2' : '1');
        break;
    }
    case 4:
        for (int i = 1; i <= 6; i++) {
            set(m - i, m - i);
            set(m + i, m - i);
            set(m - i, m + i);
            set(m + i, m + i);
        }
        set(m, m, '2');
        break;
    }
    return g;
}

bool validGrid(const std::string& g) {
    return g.size() == size_t(cells * cells) && std::all_of(g.begin(), g.end(), [](char c) { return c >= '0' && c <= '3'; });
}

// two cells per hex digit, four values each
std::string exportCode(const std::string& grid) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out(codePrefix);
    for (size_t i = 0; i < grid.size(); i += 2) {
        int a = grid[i] - '0', b = i + 1 < grid.size() ? grid[i + 1] - '0' : 0;
        out += hex[std::clamp(a, 0, 3) * 4 + std::clamp(b, 0, 3)];
    }
    return out;
}

bool importCode(std::string_view code, std::string& grid) {
    while (!code.empty() && std::isspace(static_cast<unsigned char>(code.back()))) code.remove_suffix(1);
    while (!code.empty() && std::isspace(static_cast<unsigned char>(code.front()))) code.remove_prefix(1);
    if (!code.starts_with(codePrefix) || code.size() <= codePrefix.size() || code.size() > codePrefix.size() + size_t(cells * cells))
        return false;
    std::string g;
    for (char c : code.substr(codePrefix.size())) {
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return false;
        g += char('0' + v / 4);
        g += char('0' + v % 4);
    }
    g.resize(size_t(cells * cells), '0');
    grid = g;
    return true;
}

std::filesystem::path folder() { return paths::root() / L"crosshairs"; }

// only a plain file name inside the crosshairs folder, whatever the config says
bool safeName(const std::string& name) {
    if (name.size() < 5 || name.size() > 120 || name.find_first_of("/\\:") != std::string::npos || name.find("..") != std::string::npos)
        return false;
    std::string ext = name.substr(name.size() - 4);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return ext == ".png";
}

std::shared_ptr<const img::Image> loadPicture(const std::filesystem::path& path) {
    std::error_code ec;
    auto size = std::filesystem::file_size(path, ec);
    if (ec || size == 0 || size > maxPictureBytes) return nullptr;
    std::ifstream in(path, std::ios::binary);
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(size))) return nullptr;
    auto img = img::decode(bytes);
    if (!img || img->width <= 0 || img->height <= 0) return nullptr;
    if (img->width > maxPicture || img->height > maxPicture) img = img::fit(*img, maxPicture);
    return std::make_shared<const img::Image>(std::move(*img));
}

void openFolder() { paths::show(folder()); }

}

Crosshair::Crosshair()
    : Module("Custom Crosshair",
             "Your own crosshair, exactly in the middle: 23 shapes, pixel art or a PNG, each with its own sizes, outline, "
             "glow, centre dot, outer lines and colors. It shows up only when the game would draw its own.") {
    present("Custom Crosshair", "Visual", "crosshair", "Your own crosshair: 23 shapes, pixel art or a PNG.");
    world::onTick([this](uintptr_t player) { tick(player); }, "Custom Crosshair tick");
    dx::onDeviceLost(releaseGpu);
    install();
    owner = this;
}

Crosshair::~Crosshair() { owner = nullptr; }

std::string Crosshair::missingPicture(const nlohmann::json& s) {
    if (config::read(s, "shape", int(Cross)) != Picture) return {};
    std::string name = config::read(s, "image", std::string());
    if (!safeName(name)) return {};
    std::error_code ec;
    return std::filesystem::exists(folder() / logger::widen(name), ec) ? std::string() : name;
}

void Crosshair::readSettings() {
    auto& s = settings();
    Style d;
    auto num = [&](const char* key, int fallback, int lo, int hi) { return std::clamp(config::read(s, key, fallback), lo, hi); };
    auto real = [&](const char* key, float fallback, float lo, float hi) { return std::clamp(config::read(s, key, fallback), lo, hi); };
    auto flag = [&](const char* key, bool fallback) { return config::read(s, key, fallback); };
    auto text = [&](const char* key) { return config::read(s, key, std::string()); };
    style_.shape = num("shape", d.shape, 0, ShapeCount - 1);
    style_.length = num("length", d.length, 0, 30);
    style_.lengthY = num("lengthY", d.lengthY, 0, 30);
    style_.splitLength = flag("splitLength", d.splitLength);
    style_.thickness = num("thickness", d.thickness, 1, 8);
    style_.gap = num("gap", d.gap, 0, 20);
    style_.round = num("round", d.round, 0, 100);
    style_.filled = num("filled", d.filled, 0, (1 << ShapeCount) - 1);
    style_.arms = num("arms", d.arms, 1, 15);
    style_.starPoints = num("starPoints", d.starPoints, 3, 8);
    style_.petals = num("petals", d.petals, 3, 8);
    style_.dotCount = num("dotCount", d.dotCount, 2, 8);
    style_.arcCount = num("arcCount", d.arcCount, 2, 6);
    style_.sharp = num("sharp", d.sharp, 0, 100);
    style_.dot = num("dot", d.dot, 1, 12);
    style_.centerDot = flag("centerDot", d.centerDot);
    style_.squareDot = flag("squareDot", d.squareDot);
    style_.dotOwn = flag("dotOwn", d.dotOwn);
    style_.dotOpacity = num("dotOpacity", d.dotOpacity, 10, 100);
    style_.outer = flag("outer", d.outer);
    style_.outerLength = num("outerLength", d.outerLength, 1, 20);
    style_.outerThickness = num("outerThickness", d.outerThickness, 1, 8);
    style_.outerGap = num("outerGap", d.outerGap, 0, 20);
    style_.outerOpacity = num("outerOpacity", d.outerOpacity, 10, 100);
    style_.outline = flag("outline", d.outline);
    style_.outlineWidth = num("outlineWidth", d.outlineWidth, 1, 4);
    style_.outlineOpacity = num("outlineOpacity", d.outlineOpacity, 10, 100);
    style_.glow = flag("glow", d.glow);
    style_.glowSize = num("glowSize", d.glowSize, 1, 16);
    style_.glowStrength = num("glowStrength", d.glowStrength, 10, 100);
    style_.glowOwn = flag("glowOwn", d.glowOwn);
    style_.smooth = flag("smooth", d.smooth);
    style_.scale = num("scale", d.scale, 50, 300);
    style_.pulseSize = num("pulseSize", d.pulseSize, 5, 60);
    style_.opacity = num("opacity", d.opacity, 10, 100);
    style_.rainbow = flag("rainbow", d.rainbow);
    style_.rainbowSpeed = real("rainbowSpeed", d.rainbowSpeed, 0.1f, 5.f);
    style_.clickColor = flag("clickColor", d.clickColor);
    style_.pulse = flag("pulse", d.pulse);
    style_.dynamic = flag("dynamic", d.dynamic);
    style_.moveSpread = num("moveSpread", d.moveSpread, 0, 16);
    style_.jumpSpread = num("jumpSpread", d.jumpSpread, 0, 16);
    style_.sneakShrink = num("sneakShrink", d.sneakShrink, 0, 8);
    style_.clickSpread = num("clickSpread", d.clickSpread, 0, 16);
    style_.target = flag("target", d.target);
    aiming_ = style_.target;
    style_.invert = flag("invert", d.invert);
    style_.rotation = num("rotation", d.rotation, 0, 359);
    style_.spin = flag("spin", d.spin);
    style_.spinSpeed = num("spinSpeed", d.spinSpeed, 10, 720);
    style_.offsetX = num("offsetX", d.offsetX, -100, 100);
    style_.offsetY = num("offsetY", d.offsetY, -100, 100);
    style_.cell = num("cell", d.cell, 1, 6);
    style_.grid = text("grid");
    if (!validGrid(style_.grid)) style_.grid = preset(0);
    style_.image = text("image");
    if (!safeName(style_.image)) style_.image.clear();
    style_.imageScale = real("imageScale", d.imageScale, 0.25f, 6.f);
    style_.tint = flag("tint", d.tint);
    for (size_t i = 0; i < std::size(roles); i++) {
        style_.*roles[i] = num(roleKeys[i], d.*roles[i], 0, paletteSize);
        Hue& h = style_.custom[i];
        h = d.custom[i];
        auto it = s.find(std::string(roleKeys[i]) + "Custom");
        if (it == s.end() || !it->is_array() || it->size() != 3) continue;
        float v[3]{};
        for (int k = 0; k < 3; k++) v[k] = (*it)[size_t(k)].is_number() ? (*it)[size_t(k)].get<float>() : 0.f;
        h = {std::clamp(v[0], 0.f, 360.f), std::clamp(v[1], 0.f, 100.f), std::clamp(v[2], 0.f, 100.f)};
    }
}

bool Crosshair::available() const { return renderHooked; }

bool Crosshair::draws() const {
    if (renderhooks::blockHitHidesCrosshair()) return false;
    return fresh_.load(std::memory_order_relaxed) || misses_ <= 2;
}

void Crosshair::onDisable() {
    fresh_.store(false, std::memory_order_relaxed);
    entity_.store(false, std::memory_order_relaxed);
    misses_ = 3;
    target_ = 0.f;
}

void Crosshair::seen(ImVec2 centre) {
    x_ = centre.x;
    y_ = centre.y;
    fresh_ = true;
}

void Crosshair::tick(uintptr_t player) {
    if (!enabled() || !aiming_.load(std::memory_order_relaxed)) return;
    bool entity = world::hitType(player) == 1;
    if (entity && !loggedTarget_) {
        logger::info("crosshair: first entity under the crosshair");
        loggedTarget_ = true;
    }
    entity_ = entity;
    tickAt_ = GetTickCount64();
}

bool Crosshair::onTarget() const { return entity_ && GetTickCount64() - tickAt_.load() <= staleMs; }

void Crosshair::save() {
    auto& s = settings();
    const Style& st = style_;
    s["shape"] = st.shape;
    s["length"] = st.length;
    s["lengthY"] = st.lengthY;
    s["splitLength"] = st.splitLength;
    s["thickness"] = st.thickness;
    s["gap"] = st.gap;
    s["round"] = st.round;
    s["filled"] = st.filled;
    s["arms"] = st.arms;
    s["starPoints"] = st.starPoints;
    s["petals"] = st.petals;
    s["dotCount"] = st.dotCount;
    s["arcCount"] = st.arcCount;
    s["sharp"] = st.sharp;
    s["dot"] = st.dot;
    s["centerDot"] = st.centerDot;
    s["squareDot"] = st.squareDot;
    s["dotOwn"] = st.dotOwn;
    s["dotOpacity"] = st.dotOpacity;
    s["outer"] = st.outer;
    s["outerLength"] = st.outerLength;
    s["outerThickness"] = st.outerThickness;
    s["outerGap"] = st.outerGap;
    s["outerOpacity"] = st.outerOpacity;
    s["outline"] = st.outline;
    s["outlineWidth"] = st.outlineWidth;
    s["outlineOpacity"] = st.outlineOpacity;
    s["glow"] = st.glow;
    s["glowSize"] = st.glowSize;
    s["glowStrength"] = st.glowStrength;
    s["glowOwn"] = st.glowOwn;
    s["smooth"] = st.smooth;
    s["scale"] = st.scale;
    s["pulseSize"] = st.pulseSize;
    s["opacity"] = st.opacity;
    s["rainbow"] = st.rainbow;
    s["rainbowSpeed"] = st.rainbowSpeed;
    s["clickColor"] = st.clickColor;
    s["pulse"] = st.pulse;
    s["dynamic"] = st.dynamic;
    s["moveSpread"] = st.moveSpread;
    s["jumpSpread"] = st.jumpSpread;
    s["sneakShrink"] = st.sneakShrink;
    s["clickSpread"] = st.clickSpread;
    s["target"] = st.target;
    s["invert"] = st.invert;
    s["rotation"] = st.rotation;
    s["spin"] = st.spin;
    s["spinSpeed"] = st.spinSpeed;
    s["offsetX"] = st.offsetX;
    s["offsetY"] = st.offsetY;
    s["cell"] = st.cell;
    s["grid"] = st.grid;
    s["image"] = st.image;
    s["imageScale"] = st.imageScale;
    s["tint"] = st.tint;
    for (size_t i = 0; i < std::size(roles); i++) {
        s[roleKeys[i]] = st.*roles[i];
        const Hue& h = st.custom[i];
        // only a colour the player made is kept, so a config stays short
        auto keep = [](float x) { return std::round(x * 100.f) / 100.f; };
        if (st.*roles[i] == paletteSize) s[std::string(roleKeys[i]) + "Custom"] = {keep(h.h), keep(h.s), keep(h.v)};
    }
    saved();
}

// a click while the game has the mouse, or a press on the preview while the menu is open
bool Crosshair::clicking() const {
    if (previewClick_) return true;
    if (ui::menuOpen() || !input::gameMouse()) return false;
    return held(VK_LBUTTON);
}

// movement is read from the keys, the way Monchi does it: W A S D, Space and Left Shift
float Crosshair::spreadTarget(bool click) const {
    if (!style_.dynamic) return 0.f;
    float t = click ? float(style_.clickSpread) : 0.f;
    if (ui::menuOpen() || !input::gameMouse()) return t;
    if (held('W') || held('A') || held('S') || held('D')) t += float(style_.moveSpread);
    if (held(VK_SPACE)) t += float(style_.jumpSpread);
    if (held(VK_LSHIFT)) t -= float(style_.sneakShrink);
    return t;
}

void Crosshair::animate(bool click) {
    int now = ImGui::GetFrameCount();
    if (now == animated_) return;
    animated_ = now;
    float dt = ImGui::GetIO().DeltaTime;
    pulse_ = ease(pulse_, click ? 1.f : 0.f, click ? 40.f : 10.f, dt);
    spread_ = ease(spread_, spreadTarget(click), 14.f, dt);
    angle_ = style_.spin ? std::fmod(angle_ + dt * float(style_.spinSpeed), 360.f) : 0.f;
}

Crosshair::Frame Crosshair::frame(ImVec2 centre, float k, float target) const {
    const Style& st = style_;
    Frame f;
    f.centre = {centre.x + float(st.offsetX) * k, centre.y + float(st.offsetY) * k};
    f.k = k * float(st.scale) / 100.f;
    f.spread = spread_;
    f.grow = st.pulse ? 1.f + pulse_ * float(st.pulseSize) / 100.f : 1.f;
    f.angle = (float(st.rotation) + angle_) * degree;
    f.aim = st.target ? target : 0.f;
    f.alpha = float(st.opacity) / 100.f;
    ImVec4 base = st.rainbow ? rainbow(st.rainbowSpeed) : rgbOf(rgb(MainRole));
    if (f.aim > 0.f) base = mix(base, rgbOf(rgb(TargetRole)), f.aim);
    if (st.clickColor) base = mix(base, rgbOf(rgb(SecondRole)), pulse_);
    f.color = shade(base, f.alpha);
    f.second = theme::rgba(rgb(SecondRole), f.alpha);
    f.dark = theme::rgba(rgb(OutlineRole), f.alpha * float(st.outlineOpacity) / 100.f);
    f.black = theme::rgba(0x000000, f.alpha * 0.9f);
    float dotAlpha = f.alpha * float(st.dotOpacity) / 100.f;
    f.dot = st.dotOwn && st.shape != Dot ? theme::rgba(rgb(DotRole), dotAlpha) : shade(base, st.shape == Dot ? f.alpha : dotAlpha);
    f.outer = shade(base, f.alpha * float(st.outerOpacity) / 100.f);
    f.glow = st.glowOwn ? theme::rgba(rgb(GlowRole), f.alpha) : shade(base, f.alpha);
    f.outline = st.outline;
    return f;
}

unsigned Crosshair::rgb(int role) const {
    int i = style_.*roles[role];
    return i >= 0 && i < paletteSize ? palette[i].rgb : style_.custom[size_t(role)].rgb();
}

// the shape in screen pixels for this frame; flat leaves out the outline and the glow (the invert blend has neither)
xhair::Geometry Crosshair::geometry(const Frame& f, bool flat) const {
    const Style& st = style_;
    int s = st.shape;
    float k = f.k, grow = f.grow;
    xhair::Geometry g;
    g.shape = s;
    g.thick = float(st.thickness) * k;
    g.length = float(st.length) * grow * k;
    g.lengthY = float(st.splitLength ? st.lengthY : st.length) * grow * k;
    g.gap = (float(st.gap) + f.spread) * k;
    g.size = (float(st.length) * grow + f.spread) * k;
    if (s == Scope) g.size = (float(st.thickness) * 0.5f + float(st.gap) + float(st.length) * 0.6f * grow + f.spread) * k;
    if (s == Arcs) g.gap = float(st.gap) * k;
    if (s == Dot || s == CrossDot || (st.centerDot && dotted(s))) g.dot = float(st.dot) * k;
    g.squareDot = st.squareDot;
    g.round = float(st.round) / 100.f;
    g.filled = (st.filled >> s) & 1;
    g.smooth = st.smooth;
    g.arms = st.arms;
    g.count = s == Star ? st.starPoints : s == Flower ? st.petals : s == Dots ? st.dotCount : s == Arcs ? st.arcCount : 5;
    g.sharp = float(st.sharp) / 100.f;
    if (st.outer && armed(s)) {
        g.outerThick = float(st.outerThickness) * k;
        g.outerLength = float(st.outerLength) * grow * k;
        g.outerGap = (float(st.outerGap) + f.spread * 0.5f) * k;
    }
    if (!flat && f.outline) g.edge = float(st.outlineWidth) * k;
    if (!flat && st.glow) {
        g.glow = float(st.glowSize) * k;
        g.glowStrength = float(st.glowStrength) / 100.f;
    }
    g.angle = f.angle;
    return xhair::snap(g);
}

namespace {

// how many degrees a shape turns before it looks the same again about its middle; a spinning crosshair goes in whole
// degrees, so it needs at most this many rasters
int period(const xhair::Geometry& g) {
    switch (g.shape) {
    case Cross:
    case CrossDot:
    case Ex:
    case Scope: return g.arms == 15 && g.lengthY == g.length ? 90 : 360;
    case Square:
    case Corners:
    case Dot: return 90;
    case Brackets: return 180;
    case Circle: return g.dot > 0.f ? 90 : 1;
    default: return 360;
    }
}

}

const std::vector<xhair::Run>& Crosshair::Cached::get(const xhair::Geometry& g, float x, float y) {
    xhair::Geometry still = g;
    still.angle = 0.f;
    if (!(still == geometry) || x != fx || y != fy || turns.size() >= 400) {
        geometry = still;
        fx = x;
        fy = y;
        turns.clear();
    }
    int key = int(std::lround(g.angle / degree * 10.f));
    auto at = turns.find(key);
    if (at == turns.end()) at = turns.emplace(key, xhair::raster(g, x, y)).first;
    return at->second;
}

// a newly picked picture shows once the worker has read it, a frame or two later
const img::Image* Crosshair::picture() {
    std::scoped_lock g(libLock_);
    if (lib_.pictureName != style_.image) {
        lib_.pictureName = style_.image;
        lib_.picture = nullptr;
    }
    picture_ = lib_.picture;
    return picture_.get();
}

void Crosshair::paint(ImDrawList* d, const Frame& f, Cached& cache) {
    const img::Image* pic = style_.shape == Picture ? picture() : nullptr;
    auto reset = ImGui::GetPlatformIO().DrawCallback_ResetRenderState;
    bool invert = style_.invert && invertible(style_.shape) && reset;
    if (!drawn(style_.shape)) {
        if (!invert) return drawPixels(d, style_, f, pic);
        if (f.aim < 1.f) {
            int grey = int((1.f - f.aim) * f.alpha * ImGui::GetStyle().Alpha * 255.f + 0.5f);
            Frame flat = f;
            flat.outline = false;
            flat.color = flat.second = flat.black = IM_COL32(grey, grey, grey, 255);
            d->AddCallback(invertOn, nullptr);
            drawPixels(d, style_, flat, pic);
            d->AddCallback(reset, nullptr);
        }
        if (f.aim > 0.f) {
            Frame hit = f;
            hit.outline = false;
            hit.color = hit.second = hit.black = theme::rgba(rgb(TargetRole), f.alpha * f.aim);
            drawPixels(d, style_, hit, pic);
        }
        return;
    }
    xhair::Geometry g = geometry(f, invert);
    if (style_.spin) {
        float turn = float(period(g));
        float deg = std::fmod(std::round(g.angle / degree), turn);
        g.angle = (deg < 0.f ? deg + turn : deg) * degree;
    }
    bool odd = xhair::oddMiddle(g);
    float px = xhair::pivot(f.centre.x, odd), py = xhair::pivot(f.centre.y, odd);
    ImVec2 o{std::floor(px), std::floor(py)};
    const auto& runs = cache.get(g, px - o.x, py - o.y);
    if (!invert) return emit(d, runs, o, {f.glow, f.dark, f.color, f.outer, f.dot});
    if (f.aim < 1.f) {
        // the blend ignores vertex alpha, so the strength goes into the grey level
        d->AddCallback(invertOn, nullptr);
        emitGrey(d, runs, o, (1.f - f.aim) * f.alpha * ImGui::GetStyle().Alpha);
        d->AddCallback(reset, nullptr);
    }
    if (f.aim > 0.f) {
        ImU32 hit = theme::rgba(rgb(TargetRole), f.alpha * f.aim);
        emit(d, runs, o, {0, 0, hit, hit, hit});
    }
}

void Crosshair::onFrame(ImDrawList* draw) {
    if (renderhooks::blockHitHidesCrosshair()) return;
    if (fresh_.exchange(false)) misses_ = 0;
    else if (misses_ <= 2) misses_++;
    auto& io = ImGui::GetIO();
    target_ = approach(target_, onTarget() ? 1.f : 0.f, io.DeltaTime / 0.05f);
    animate(clicking());
    if (!showing()) return;
    ImVec2 c{x_.load(), y_.load()}, mid = io.DisplaySize * 0.5f;
    bool known = c.x > 0.f && c.y > 0.f && c.x < io.DisplaySize.x && c.y < io.DisplaySize.y;
    if (!logged_) {
        logger::info("crosshair: replacing the game's crosshair, {}", known ? "centre from the game" : "centre of the window");
        logged_ = true;
    }
    // The game puts its 16 unit rect on whole GUI units, which can be a pixel or two off the window's middle; near
    // it, the exact middle wins.
    if (!known || (std::fabs(c.x - mid.x) <= 8.f && std::fabs(c.y - mid.y) <= 8.f)) c = mid;
    paint(draw, frame(c, ui::scale(), target_), game_);
}

// a little scene behind the crosshair: bright sky, dark ground, and with the target colour on a player who
// steps under it now and then; pressing on it tries the click effects
void Crosshair::preview() {
    float sc = ui::scale();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float width = std::floor(ImGui::GetContentRegionAvail().x), height = std::round(136.f * sc);
    ImVec2 at = ImGui::GetCursorScreenPos();
    ImVec2 p{std::floor(at.x), std::floor(at.y)}, q{p.x + width, p.y + height};
    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton("preview", {width, height});
    previewClick_ = ImGui::IsItemActive();
    animate(clicking());
    float r = theme::corner(), horizon = std::round(p.y + height * 0.68f), grass = std::round(5.f * sc);
    d->AddRectFilled(p, {q.x, p.y + r}, theme::rgba(0x8FC3F2, 1.f), r, ImDrawFlags_RoundCornersTop);
    d->AddRectFilledMultiColor({p.x, p.y + r}, {q.x, horizon}, theme::rgba(0x8FC3F2, 1.f), theme::rgba(0x8FC3F2, 1.f),
                               theme::rgba(0xD2E8FB, 1.f), theme::rgba(0xD2E8FB, 1.f));
    d->AddRectFilled({p.x, horizon}, {q.x, horizon + grass}, theme::rgba(0x5EA845, 1.f));
    d->AddRectFilled({p.x, horizon + grass}, q, theme::rgba(0x6B4C31, 1.f), r, ImDrawFlags_RoundCornersBottom);

    ImVec2 c{std::floor(p.x + width * 0.5f), std::floor(p.y + height * 0.5f)};
    float t = float(ImGui::GetTime());
    float aim = 0.f;
    if (style_.target) {
        float phase = std::fmod(t, 3.6f);
        float in = smooth((phase - 1.4f) / 0.4f) - smooth((phase - 3.2f) / 0.4f);
        float u = std::round(3.f * sc), body = 4.f * u;
        float fx = std::round(c.x + (1.f - in) * 26.f * u - body * 0.5f), feet = horizon + std::round(2.f * sc);
        auto part = [&](float x0, float y0, float x1, float y1, unsigned rgb) {
            d->AddRectFilled({fx + x0 * u, feet - y1 * u}, {fx + x1 * u, feet - y0 * u}, theme::rgba(rgb, 1.f));
        };
        part(0.f, 0.f, 2.f, 6.f, 0x3D4A8C);
        part(2.f, 0.f, 4.f, 6.f, 0x343F7A);
        part(0.f, 6.f, 4.f, 12.f, 0x3FA7A0);
        part(-1.5f, 6.5f, 0.f, 12.f, 0xD8A27A);
        part(4.f, 6.5f, 5.5f, 12.f, 0xD8A27A);
        part(0.f, 12.f, 4.f, 16.f, 0xD8A27A);
        part(0.f, 15.f, 4.f, 16.f, 0x4B3021);
        bool under = c.x > fx && c.x < fx + body && c.y > feet - 16.f * u && c.y < feet;
        demoAim_ = approach(demoAim_, under ? 1.f : 0.f, ImGui::GetIO().DeltaTime / 0.05f);
        aim = demoAim_;
    }
    d->AddRect(p, q, theme::line(1.f), r, 0, 1.f);
    Frame f = frame(c, sc, aim);
    f.centre = c;
    d->PushClipRect(p, q, true);
    paint(d, f, preview_);
    d->PopClipRect();
    ImGui::Dummy({width, 4.f * sc});
    if (style_.clickColor || style_.pulse || (style_.dynamic && style_.clickSpread > 0))
        theme::hint("Press on the picture to try the click effects.");
}

// one click sets a whole look; your pixel art, picture, movement, target colour and position stay as they are
void Crosshair::styles() {
    int picked = -1;
    if (!theme::chips("styles", styleNames, picked)) return;
    Style next;
    next.grid = style_.grid;
    next.cell = style_.cell;
    next.image = style_.image;
    next.imageScale = style_.imageScale;
    next.tint = style_.tint;
    next.dynamic = style_.dynamic;
    next.moveSpread = style_.moveSpread;
    next.jumpSpread = style_.jumpSpread;
    next.sneakShrink = style_.sneakShrink;
    next.clickSpread = style_.clickSpread;
    next.target = style_.target;
    next.targetColor = style_.targetColor;
    next.offsetX = style_.offsetX;
    next.offsetY = style_.offsetY;
    next.custom = style_.custom;
    switch (picked) {
    case 0:
        next.length = 6;
        break;
    case 1:
        next.length = 4;
        next.gap = 2;
        next.outer = true;
        next.outerLength = 3;
        next.outerGap = 3;
        next.outerOpacity = 55;
        next.color = 7;
        next.clickColor = false;
        next.pulse = false;
        break;
    case 2:
        next.shape = Dot;
        next.dot = 4;
        next.squareDot = true;
        next.clickColor = false;
        next.pulse = false;
        break;
    case 3:
        next.shape = Scope;
        next.length = 10;
        next.gap = 4;
        next.thickness = 1;
        next.centerDot = true;
        next.dot = 1;
        next.pulse = false;
        break;
    case 4:
        next.shape = Heart;
        next.length = 6;
        next.color = 1;
        next.second = 4;
        next.glow = true;
        next.glowSize = 5;
        next.glowStrength = 45;
        next.pulseSize = 30;
        break;
    case 5:
        next.shape = Flower;
        next.length = 7;
        next.color = 1;
        next.second = 2;
        next.centerDot = true;
        next.dot = 3;
        next.dotOwn = true;
        next.dotColor = 5;
        break;
    case 6:
        next.shape = Crystal;
        next.length = 8;
        next.color = 2;
        next.second = 1;
        next.glow = true;
        next.glowOwn = true;
        next.glowColor = 1;
        next.glowStrength = 40;
        break;
    case 7:
        next.shape = Sparkle;
        next.length = 8;
        next.second = 5;
        next.glow = true;
        next.glowOwn = true;
        next.glowColor = 7;
        next.glowStrength = 55;
        break;
    default:
        next.length = 3;
        next.gap = 1;
        next.thickness = 1;
        next.outline = false;
        next.opacity = 85;
        next.clickColor = false;
        next.pulse = false;
        break;
    }
    style_ = next;
    aiming_ = style_.target;
    save();
}

namespace {

// a shape's tile, drawn with the shape's own code at the size of the tile
xhair::Geometry tileShape(const Style& st, int shape, float sc) {
    xhair::Geometry g;
    g.shape = shape;
    g.thick = 2.f * sc;
    g.length = g.lengthY = 8.f * sc;
    g.gap = 3.f * sc;
    g.size = 13.f * sc;
    g.round = float(st.round) / 100.f;
    g.filled = (st.filled >> shape) & 1;
    g.sharp = float(st.sharp) / 100.f;
    g.arms = shape == Ex ? 15 : st.arms;
    g.count = shape == Star ? st.starPoints : shape == Flower ? st.petals : shape == Dots ? st.dotCount : shape == Arcs ? st.arcCount : 5;
    if (shape == Dot) g.dot = 7.f * sc;
    if (shape == CrossDot) g.dot = 4.f * sc;
    if (shape == Scope) g.length = g.lengthY = 9.f * sc;
    if (shape == Dots) g.thick = 3.f * sc, g.size = 12.f * sc;
    // the chevron aims with its tip; in a tile it sits in the middle
    if (shape == Chevron) g.size = 11.f * sc, g.gap = -5.5f * sc;
    return xhair::snap(g);
}

}

void Crosshair::shapes() {
    float sc = ui::scale(), size = std::round(46.f * sc), gap = std::round(6.f * sc), r = theme::corner();
    float width = std::floor(ImGui::GetContentRegionAvail().x);
    int perRow = std::max(1, int((width + gap) / (size + gap)));
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImVec2 at = ImGui::GetCursorScreenPos();
    at = {std::floor(at.x), std::floor(at.y)};
    for (int n = 0; n < ShapeCount; n++) {
        int i = shapeOrder[n];
        ImVec2 p{at.x + float(n % perRow) * (size + gap), at.y + float(n / perRow) * (size + gap)}, q{p.x + size, p.y + size};
        ImGui::SetCursorScreenPos(p);
        ImGui::PushID(i);
        bool pressed = ImGui::InvisibleButton("shape", {size, size});
        bool hover = ImGui::IsItemHovered();
        ImGui::PopID();
        bool on = style_.shape == i;
        d->AddRectFilled(p, q, on ? theme::accent(0.14f) : theme::raised(1.f), r);
        d->AddRect(p, q, on ? theme::accent(1.f) : hover ? theme::muted(0.35f) : theme::line(1.f), r, 0, on ? std::round(1.5f * sc) : 1.f);
        ImU32 ink = on ? theme::accent(1.f) : theme::text(hover ? 1.f : 0.78f);
        ImVec2 c{p.x + size * 0.5f, p.y + size * 0.5f};
        if (i == Picture) {
            const img::Image* pic = picture();
            if (pic) thumb(d, *pic, c, size * 0.62f);
            else {
                ImFont* font = theme::mono();
                float fs = std::round(std::min(12.f * sc, size * 0.34f));
                ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0.f, "PNG");
                d->AddText(font, fs, {std::floor(c.x - ts.x * 0.5f), std::floor(c.y - ts.y * 0.5f)}, ink, "PNG");
            }
        } else if (i == Pixels) {
            Style art;
            art.cell = 2;
            art.grid = style_.grid;
            Frame f;
            f.centre = c;
            f.k = sc;
            f.color = f.second = ink;
            f.outline = false;
            drawGrid(Pen{d, c}, art, f, true);
        } else {
            xhair::Geometry g = tileShape(style_, i, sc);
            bool odd = xhair::oddMiddle(g);
            float px = xhair::pivot(c.x, odd), py = xhair::pivot(c.y, odd);
            ImVec2 o{std::floor(px), std::floor(py)};
            emit(d, icons_[size_t(i)].get(g, px - o.x, py - o.y), o, {0, 0, ink, ink, ink});
        }
        if (hover) theme::tip(i18n::tr(shapeNames[i]));
        if (pressed && !on) {
            style_.shape = i;
            save();
        }
    }
    int rows = (ShapeCount + perRow - 1) / perRow;
    ImGui::SetCursorScreenPos(at);
    ImGui::Dummy({width, float(rows) * (size + gap) - gap});
}

void Crosshair::sizes() {
    int s = style_.shape;
    if (s == Pixels) return editor();
    if (s == Picture) return library();
    auto slider = [this](const char* label, int& value, int min, int max, const char* format = "%d px") {
        if (theme::slider(label, &value, min, max, format, true)) save();
    };
    auto toggle = [this](const char* label, bool& value) {
        if (!theme::toggleRow(label, value)) return;
        value = !value;
        save();
    };
    bool arm = armed(s), filled = (style_.filled >> s) & 1;
    if (closed(s) && theme::toggleRow("Filled", filled)) {
        style_.filled ^= 1 << s;
        filled = !filled;
        save();
    }
    if (s != Dot) {
        const char* label = arm ? (style_.splitLength ? "Sideways length" : "Length")
                            : s == Circle || s == Arcs ? "Radius"
                            : s == Dots         ? "Distance"
                                                : "Size";
        slider(label, style_.length, arm ? 0 : 2, 30);
    }
    if (arm && s != Tee) {
        toggle("Own length up and down", style_.splitLength);
        if (style_.splitLength) slider("Up and down length", style_.lengthY, 0, 30);
    }
    if (arm || (closed(s) && !filled) || s == Chevron || s == Brackets || s == Corners || s == Arcs || s == Dots)
        slider(s == Dots ? "Dot size" : "Thickness", style_.thickness, 1, 8);
    if (arm) slider("Gap", style_.gap, 0, 20);
    if (s == Chevron) slider("Below the middle", style_.gap, 0, 20);
    if (s == Arcs) slider("Gap between arcs", style_.gap, 0, 20);
    if (s == Star) slider("Points", style_.starPoints, 3, 8, "%d");
    if (s == Flower) slider("Petals", style_.petals, 3, 8, "%d");
    if (s == Dots) slider("Dots", style_.dotCount, 2, 8, "%d");
    if (s == Arcs) slider("Arcs", style_.arcCount, 2, 6, "%d");
    if (s == Star || s == Sparkle) slider("Sharpness", style_.sharp, 0, 100, "%d %%");
    bool roundable = arm || s == Square || s == Diamond || s == Triangle || s == Hexagon || s == Star || s == Sparkle ||
                     s == Bow || s == Brackets || s == Corners;
    if (roundable) slider("Roundness", style_.round, 0, 100, "%d %%");
    if (arm && s != Tee) {
        int picked = int(std::find(std::begin(armMasks), std::end(armMasks), style_.arms) - std::begin(armMasks));
        if (picked >= int(std::size(armMasks))) picked = -1;
        if (theme::chips("arms", armNames, picked) && picked >= 0) {
            style_.arms = armMasks[picked];
            save();
        }
    }
}

void Crosshair::centre() {
    int s = style_.shape;
    if (!drawn(s)) return;
    float sc = ui::scale();
    if (s != Dot && s != CrossDot) {
        ImGui::Dummy({0.f, 4.f * sc});
        if (theme::toggleRow("Center dot", style_.centerDot)) {
            style_.centerDot = !style_.centerDot;
            save();
        }
        if (!style_.centerDot) return;
    }
    if (theme::slider(s == Dot ? "Dot size" : "Center dot size", &style_.dot, 1, 12, "%d px", true)) save();
    int square = style_.squareDot ? 1 : 0;
    if (theme::chips("dotshape", dotNames, square)) {
        style_.squareDot = square == 1;
        save();
    }
    if (style_.dot <= 3) theme::hint("Up to 3 pixels a dot is always square, the sharpest it gets.");
    if (s == Dot) return;
    if (theme::slider("Center dot opacity", &style_.dotOpacity, 10, 100, "%d %%", true)) save();
    ImVec2 row = ImGui::GetCursorScreenPos();
    if (theme::toggleRow("Own center dot color", style_.dotOwn)) {
        style_.dotOwn = !style_.dotOwn;
        save();
    }
    if (!style_.dotOwn) return;
    ImGui::SetCursorScreenPos({row.x, row.y + 26.f * sc});
    colorRow("dotcolor", DotRole);
}

void Crosshair::outerLines() {
    if (!armed(style_.shape)) return;
    float sc = ui::scale();
    ImGui::Dummy({0.f, 4.f * sc});
    if (theme::toggleRow("Outer lines", style_.outer)) {
        style_.outer = !style_.outer;
        save();
    }
    if (!style_.outer) return;
    auto slider = [this](const char* label, int& value, int min, int max, const char* format = "%d px") {
        if (theme::slider(label, &value, min, max, format, true)) save();
    };
    slider("Outer length", style_.outerLength, 1, 20);
    slider("Outer thickness", style_.outerThickness, 1, 8);
    slider("Outer gap", style_.outerGap, 0, 20);
    slider("Outer opacity", style_.outerOpacity, 10, 100, "%d %%");
    theme::hint("A second set of arms past the first, like in tactical shooters.");
}

void Crosshair::edges() {
    float sc = ui::scale();
    int s = style_.shape;
    theme::heading("Edges and glow");
    auto slider = [this](const char* label, int& value, int min, int max, const char* format = "%d px") {
        if (theme::slider(label, &value, min, max, format, true)) save();
    };
    if (drawn(s) && theme::toggleRow("Smooth edges", style_.smooth)) {
        style_.smooth = !style_.smooth;
        save();
    }
    if (drawn(s) && !style_.smooth) theme::hint("Hard pixels like the game's own crosshair.");
    bool inverted = style_.invert && invertible(s);
    ImVec2 row = ImGui::GetCursorScreenPos();
    if (theme::toggleRow("Outline", style_.outline, !inverted)) {
        style_.outline = !style_.outline;
        save();
    }
    if (style_.outline && !inverted) {
        ImGui::SetCursorScreenPos({row.x, row.y + 26.f * sc});
        colorRow("outline", OutlineRole);
        ImGui::Dummy({0.f, 2.f * sc});
        slider("Outline width", style_.outlineWidth, 1, 4);
        slider("Outline opacity", style_.outlineOpacity, 10, 100, "%d %%");
    }
    if (drawn(s)) {
        ImGui::Dummy({0.f, 4.f * sc});
        if (theme::toggleRow("Glow", style_.glow && !inverted, !inverted)) {
            style_.glow = !style_.glow;
            save();
        }
        if (style_.glow && !inverted) {
            slider("Glow size", style_.glowSize, 1, 16);
            slider("Glow strength", style_.glowStrength, 10, 100, "%d %%");
            row = ImGui::GetCursorScreenPos();
            if (theme::toggleRow("Own glow color", style_.glowOwn)) {
                style_.glowOwn = !style_.glowOwn;
                save();
            }
            if (style_.glowOwn) {
                ImGui::SetCursorScreenPos({row.x, row.y + 26.f * sc});
                colorRow("glowcolor", GlowRole);
            }
        }
    }
    ImGui::Dummy({0.f, 4.f * sc});
    slider("Overall size", style_.scale, 50, 300, "%d %%");
}

bool Crosshair::colorRow(const char* id, int role, bool lit) {
    bool changed = theme::ownSwatches(id, palette, style_.*roles[role], style_.custom[size_t(role)], lit);
    if (changed) save();
    return changed;
}

void Crosshair::edited() {
    style_.shape = Pixels;
    save();
}

void Crosshair::put(int x, int y, char value) {
    if (x < 0 || y < 0 || x >= cells || y >= cells || !validGrid(style_.grid)) return;
    char& cell = style_.grid[size_t(y * cells + x)];
    if (cell == value) return;
    cell = value;
    edited();
}

void Crosshair::editor() {
    float sc = ui::scale();
    if (theme::slider("Pixel size", &style_.cell, 1, 6, "%d px", true)) save();
    int shown = cells * int(std::max(1.f, std::round(float(style_.cell) * sc)));
    theme::hint(i18n::fmt("On screen: {} x {} pixels", shown, shown).c_str());
    ImGui::Dummy({0.f, 4.f * sc});

    float cs = std::floor(14.f * sc), side = cs * float(cells);
    ImVec2 o = ImGui::GetCursorScreenPos();
    o = {std::floor(o.x), std::floor(o.y)};
    ImGui::SetCursorScreenPos(o);
    ImGui::InvisibleButton("grid", {side, side}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    bool active = ImGui::IsItemActive(), hovered = ImGui::IsItemHovered();
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(o, {o.x + side, o.y + side}, theme::raised(1.f), theme::corner());
    ImVec2 mouse = ImGui::GetIO().MousePos;
    int mx = int(std::floor((mouse.x - o.x) / cs)), my = int(std::floor((mouse.y - o.y) / cs));
    bool inside = mx >= 0 && my >= 0 && mx < cells && my < cells;
    auto cellColor = [&](char v) {
        if (v == '2') return theme::rgba(rgb(SecondRole), 1.f);
        if (v == '3') return theme::rgba(0x000000, 1.f);
        return theme::rgba(rgb(MainRole), 1.f);
    };
    for (int y = 0; y < cells; y++)
        for (int x = 0; x < cells; x++) {
            char v = style_.grid[size_t(y * cells + x)];
            ImVec2 a{o.x + float(x) * cs, o.y + float(y) * cs};
            if (v != '0') d->AddRectFilled({a.x + 1.f, a.y + 1.f}, {a.x + cs - 1.f, a.y + cs - 1.f}, cellColor(v));
        }
    for (int i = 1; i < cells; i++) {
        float at = float(i) * cs;
        d->AddLine({o.x + at, o.y}, {o.x + at, o.y + side}, theme::line(0.7f));
        d->AddLine({o.x, o.y + at}, {o.x + side, o.y + at}, theme::line(0.7f));
    }
    float mid = float(cells / 2) * cs;
    d->AddRect({o.x + mid, o.y + mid}, {o.x + mid + cs, o.y + mid + cs}, theme::accent(0.45f));
    if ((hovered || active) && inside) {
        ImVec2 a{o.x + float(mx) * cs, o.y + float(my) * cs};
        d->AddRect(a, {a.x + cs, a.y + cs}, theme::accent(1.f), 0.f, 0, std::round(1.5f * sc));
        if (active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) put(mx, my, char('0' + brush_));
        if (active && ImGui::IsMouseDown(ImGuiMouseButton_Right)) put(mx, my, '0');
    }
    ImGui::Dummy({0.f, 4.f * sc});
    theme::hint("Left click paints, right click erases.");
    int brush = brush_ - 1;
    if (theme::chips("brush", brushNames, brush)) brush_ = brush + 1;

    ImGui::Dummy({0.f, 4.f * sc});
    int none = -1;
    if (theme::chips("presets", presetNames, none)) {
        style_.grid = preset(none);
        edited();
    }
    none = -1;
    if (theme::chips("edit", editNames, none)) {
        std::string next(size_t(cells * cells), '0');
        static constexpr int by[4][2] = {{0, -1}, {0, 1}, {-1, 0}, {1, 0}};
        for (int y = 0; y < cells; y++)
            for (int x = 0; x < cells; x++) {
                char v = style_.grid[size_t(y * cells + x)];
                if (none == 1) next[size_t(y * cells + cells - 1 - x)] = v;
                if (none < 2) continue;
                int nx = x + by[none - 2][0], ny = y + by[none - 2][1];
                if (nx >= 0 && ny >= 0 && nx < cells && ny < cells) next[size_t(ny * cells + nx)] = v;
            }
        style_.grid = next;
        edited();
    }
    none = -1;
    if (theme::chips("share", shareNames, none)) {
        status_.clear();
        if (none == 0) {
            ImGui::SetClipboardText(exportCode(style_.grid).c_str());
            status_ = i18n::tr("Code copied.");
        } else if (none == 1) {
            const char* clip = ImGui::GetClipboardText();
            if (clip && importCode(clip, style_.grid)) edited();
            else status_ = i18n::tr("The clipboard holds no crosshair code.");
        } else {
            saveGrid();
        }
    }
    if (!status_.empty()) theme::hint(status_.c_str());
}

void Crosshair::saveGrid() {
    img::Image img{cells, cells, std::vector<uint8_t>(size_t(cells * cells * 4), 0)};
    for (size_t i = 0; i < size_t(cells * cells); i++) {
        char v = style_.grid[i];
        if (v == '0') continue;
        unsigned c = v == '2' ? rgb(SecondRole) : v == '3' ? 0x000000 : rgb(MainRole);
        img.rgba[i * 4] = uint8_t(c >> 16);
        img.rgba[i * 4 + 1] = uint8_t(c >> 8);
        img.rgba[i * 4 + 2] = uint8_t(c);
        img.rgba[i * 4 + 3] = 255;
    }
    std::scoped_lock g(libLock_);
    lib_.toSave = std::move(img);
}

void Crosshair::work() {
    std::optional<img::Image> toSave;
    std::string want;
    {
        std::scoped_lock g(libLock_);
        toSave = std::exchange(lib_.toSave, std::nullopt);
        want = lib_.pictureName;
    }
    if (toSave) {
        std::error_code ec;
        std::filesystem::create_directories(folder(), ec);
        std::string name;
        for (int n = 1; n < 1000 && name.empty(); n++) {
            std::string next = "crosshair-" + std::to_string(n) + ".png";
            if (!std::filesystem::exists(folder() / next, ec)) name = next;
        }
        std::string png = img::encodePng(*toSave);
        bool written = false;
        if (!name.empty() && !png.empty()) {
            std::ofstream out(folder() / name, std::ios::binary);
            written = bool(out.write(png.data(), std::streamsize(png.size())));
        }
        std::scoped_lock g(libLock_);
        lib_.status = written ? i18n::fmt("Saved as {}. You find it under PNG image.", name) : i18n::tr("Could not save the crosshair.");
        listNow_ = true;
    }
    if (want != loadedName_) {
        auto image = safeName(want) ? loadPicture(folder() / logger::widen(want)) : nullptr;
        loadedName_ = want;
        std::scoped_lock g(libLock_);
        if (lib_.pictureName == want) lib_.picture = std::move(image);
    }
    const ULONGLONG now = GetTickCount64();
    const bool open = now - listAsked_.load() < 1000;
    if (listNow_.exchange(false) || (open && now - scannedAt_ >= 1500)) scanFolder();
}

void Crosshair::scanFolder() {
    scannedAt_ = GetTickCount64();
    std::shared_ptr<const SavedList> before;
    {
        std::scoped_lock g(libLock_);
        before = lib_.saved;
    }
    static const SavedList none;
    const SavedList& known = before ? *before : none;
    auto list = std::make_shared<SavedList>();
    SavedList& found = *list;
    std::map<std::string, std::filesystem::file_time_type> brokenNow;
    std::error_code ec;
    for (auto it = std::filesystem::directory_iterator(folder(), ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        if (found.size() >= maxSaved) break;
        const auto& path = it->path();
        std::string name = logger::narrow(path.filename().wstring());
        if (!safeName(name) || !it->is_regular_file(ec)) continue;
        auto at = it->last_write_time(ec);
        auto old = known.find(name);
        if (old != known.end() && old->second.at == at) {
            found[name] = old->second;
            continue;
        }
        // a file that did not decode is only tried again once it changes
        if (auto bad = broken_.find(name); bad != broken_.end() && bad->second == at) {
            brokenNow[name] = at;
            continue;
        }
        if (auto image = loadPicture(path)) found[name] = {at, image};
        else brokenNow[name] = at;
    }
    broken_ = std::move(brokenNow);
    std::scoped_lock g(libLock_);
    // a picture in use that changed on disk shows the new one
    if (auto in = found.find(lib_.pictureName); in != found.end()) lib_.picture = in->second.image;
    lib_.saved = std::move(list);
}

// saved crosshairs are plain PNG files, so ones drawn elsewhere can go into the folder too
void Crosshair::library() {
    float sc = ui::scale();
    listAsked_ = GetTickCount64();
    std::shared_ptr<const SavedList> saved;
    {
        std::scoped_lock g(libLock_);
        saved = lib_.saved;
    }
    static const SavedList noFiles;
    const SavedList& list = saved ? *saved : noFiles;
    if (theme::sliderf("Image pixel size", &style_.imageScale, 0.25f, 6.f, 0.25f, 1.f, "%.2f")) save();
    if (theme::toggleRow("Tint with the crosshair color", style_.tint)) {
        style_.tint = !style_.tint;
        save();
    }
    theme::heading("Saved crosshairs");
    if (saved && saved->empty()) theme::hint("None yet. Save your pixel art as a PNG, or put PNG files of up to 64 pixels into the crosshairs folder.");
    ImDrawList* d = ImGui::GetWindowDrawList();
    float width = std::floor(ImGui::GetContentRegionAvail().x), height = std::round(36.f * sc), r = theme::corner();
    for (const auto& [name, entry] : list) {
        ImVec2 p = ImGui::GetCursorScreenPos();
        p = {std::floor(p.x), std::floor(p.y)};
        ImVec2 q{p.x + width, p.y + height};
        ImGui::SetCursorScreenPos(p);
        ImGui::PushID(name.c_str());
        bool pressed = ImGui::InvisibleButton("saved", {width, height});
        bool hover = ImGui::IsItemHovered();
        ImGui::PopID();
        bool on = style_.image == name;
        d->AddRectFilled(p, q, on ? theme::accent(0.12f) : hover ? theme::raised(1.f) : theme::panel(0.f), r);
        if (on) d->AddRect(p, q, theme::accent(1.f), r, 0, 1.f);
        float box = height - std::round(8.f * sc);
        ImVec2 b{p.x + std::round(4.f * sc), p.y + std::round(4.f * sc)};
        d->AddRectFilled(b, {b.x + box, b.y + box}, theme::raised(1.f), r);
        thumb(d, *entry.image, {std::floor(b.x + box * 0.5f), std::floor(b.y + box * 0.5f)}, box - std::round(6.f * sc));
        float fs = std::round(14.f * sc);
        const char* tag = i18n::tr(on ? "in use" : "use");
        ImVec2 ts = theme::regular()->CalcTextSizeA(fs, FLT_MAX, 0.f, tag);
        // file names run up to 120 characters; a long one stops short of the tag
        d->PushClipRect(p, {std::floor(q.x - ts.x - 20.f * sc), q.y}, true);
        d->AddText(theme::regular(), fs, {std::floor(b.x + box + 10.f * sc), std::floor(p.y + (height - fs) * 0.5f)}, theme::text(0.9f), name.c_str());
        d->PopClipRect();
        d->AddText(theme::regular(), fs, {std::floor(q.x - ts.x - 12.f * sc), std::floor(p.y + (height - fs) * 0.5f)},
                   on ? theme::accent(1.f) : theme::muted(hover ? 1.f : 0.7f), tag);
        if (pressed && !on) {
            style_.image = name;
            style_.shape = Picture;
            save();
        }
        ImGui::Dummy({0.f, 2.f * sc});
    }
    ImGui::Dummy({0.f, 2.f * sc});
    int none = -1;
    if (theme::chips("folder", folderNames, none)) openFolder();
    if (!status_.empty()) theme::hint(status_.c_str());
}

void Crosshair::colors() {
    float sc = ui::scale();
    theme::heading("Color");
    colorRow("color", MainRole, !style_.invert && !style_.rainbow);
    ImGui::Dummy({0.f, 2.f * sc});
    if (theme::toggleRow("Rainbow", style_.rainbow, !style_.invert)) {
        style_.rainbow = !style_.rainbow;
        save();
    }
    if (style_.rainbow && !style_.invert && theme::sliderf("Rainbow speed", &style_.rainbowSpeed, 0.1f, 5.f, 0.1f, 1.f, "%.1f")) save();
    if (theme::slider("Opacity", &style_.opacity, 10, 100, "%d %%", true)) save();
    bool canInvert = invertible(style_.shape);
    if (theme::toggleRow("Invert like vanilla", style_.invert && canInvert, canInvert)) {
        style_.invert = !style_.invert;
        save();
    }
    if (!canInvert) theme::hint("Not for PNG images.");
    else if (style_.invert) theme::hint("Like the game's crosshair: it inverts the colors under it, so it shows on light and dark backgrounds.");
    ImGui::Dummy({0.f, 4.f * sc});
    bool aim = world::hooked();
    ImVec2 row = ImGui::GetCursorScreenPos();
    if (theme::toggleRow("Color on target", style_.target && aim, aim)) {
        style_.target = !style_.target;
        aiming_ = style_.target;
        save();
    }
    if (!aim) {
        theme::hint("Needs the player tick, which is missing on this Minecraft version.");
        return;
    }
    if (!style_.target) return;
    ImGui::SetCursorScreenPos({row.x, row.y + 26.f * sc});
    colorRow("target", TargetRole);
    ImGui::Dummy({0.f, 2.f * sc});
    theme::hint("While a player or mob in hitting range is under the crosshair.");
}

void Crosshair::clicks() {
    float sc = ui::scale();
    theme::heading("Clicking");
    ImVec2 row = ImGui::GetCursorScreenPos();
    if (theme::toggleRow("Color while clicking", style_.clickColor)) {
        style_.clickColor = !style_.clickColor;
        save();
    }
    if (style_.clickColor || style_.shape == Pixels) {
        ImGui::SetCursorScreenPos({row.x, row.y + 26.f * sc});
        colorRow("second", SecondRole);
        ImGui::Dummy({0.f, 2.f * sc});
        if (style_.shape == Pixels) theme::hint("Also the second color of your pixel art.");
    }
    if (theme::toggleRow("Pulse while clicking", style_.pulse)) {
        style_.pulse = !style_.pulse;
        save();
    }
    if (style_.pulse && theme::slider("Pulse strength", &style_.pulseSize, 5, 60, "%d %%")) save();
}


void Crosshair::motion() {
    float sc = ui::scale();
    auto slider = [this](const char* label, int& value, int min, int max, const char* format) {
        if (theme::slider(label, &value, min, max, format)) save();
    };
    theme::heading("Movement");
    if (theme::toggleRow("Dynamic (walking, jumping, sneaking)", style_.dynamic)) {
        style_.dynamic = !style_.dynamic;
        save();
    }
    if (style_.dynamic) {
        slider("Spread while walking", style_.moveSpread, 0, 16, "%d px");
        slider("Spread while jumping", style_.jumpSpread, 0, 16, "%d px");
        slider("Shrink while sneaking", style_.sneakShrink, 0, 8, "%d px");
        slider("Spread while clicking", style_.clickSpread, 0, 16, "%d px");
        theme::hint("Reads W, A, S, D, Space and Left Shift, only while you play.");
    }
    ImGui::Dummy({0.f, 6.f * sc});
    theme::heading("Position");
    slider("Rotation", style_.rotation, 0, 359, "%d°");
    if (theme::toggleRow("Constant spin", style_.spin)) {
        style_.spin = !style_.spin;
        save();
    }
    if (style_.spin) slider("Spin speed", style_.spinSpeed, 10, 720, "%d°/s");
    slider("Offset X", style_.offsetX, -100, 100, "%d px");
    slider("Offset Y", style_.offsetY, -100, 100, "%d px");
}

void Crosshair::drawSettings() {
    float sc = ui::scale();
    {
        std::scoped_lock g(libLock_);
        if (!lib_.status.empty()) status_ = std::exchange(lib_.status, std::string());
    }
    preview();
    ImGui::Dummy({0.f, 4.f * sc});
    theme::heading("Styles");
    styles();
    ImGui::Dummy({0.f, 6.f * sc});
    theme::heading("Shape");
    shapes();
    ImGui::Dummy({0.f, 6.f * sc});
    sizes();
    centre();
    outerLines();
    ImGui::Dummy({0.f, 6.f * sc});
    edges();
    ImGui::Dummy({0.f, 6.f * sc});
    colors();
    ImGui::Dummy({0.f, 6.f * sc});
    clicks();
    ImGui::Dummy({0.f, 6.f * sc});
    motion();
    ImGui::Dummy({0.f, 6.f * sc});
    const char* now = !showing() ? "none right now" : style_.target && onTarget() ? "replaced, target in sight" : "replaced";
    theme::stat("In game", i18n::tr(now));
    if (const char* main = mainclient::name(client::mainChoice().main); *main)
        theme::hint(i18n::fmt("If {} has its own crosshair on, turn it off there, or the two get in each other's way.", main).c_str());
}

static const i18n::Entry german[] = {
    {"Your own crosshair: 23 shapes, pixel art or a PNG.", "Dein eigenes Fadenkreuz: 23 Formen, Pixel-Art oder ein PNG."},
    {"White", "Weiß"},
    {"Pink", "Rosa"},
    {"Purple", "Lila"},
    {"Green", "Grün"},
    {"Red", "Rot"},
    {"Yellow", "Gelb"},
    {"Blue", "Blau"},
    {"Cyan", "Türkis"},
    {"Orange", "Orange"},
    {"Black", "Schwarz"},
    {"Cross", "Kreuz"},
    {"Dot", "Punkt"},
    {"Circle", "Kreis"},
    {"Cross + Dot", "Kreuz + Punkt"},
    {"Heart", "Herz"},
    {"Square", "Quadrat"},
    {"Diamond", "Raute"},
    {"Triangle", "Dreieck"},
    {"Pixel art", "Pixel-Art"},
    {"PNG image", "PNG-Bild"},
    {"Star", "Stern"},
    {"Sparkle", "Funkeln"},
    {"Flower", "Blume"},
    {"Chevron", "Pfeil"},
    {"Brackets", "Klammern"},
    {"Corners", "Ecken"},
    {"Scope", "Zielfernrohr"},
    {"Hexagon", "Sechseck"},
    {"Crystal", "Kristall"},
    {"Moon", "Mond"},
    {"Split circle", "Geteilter Kreis"},
    {"Bow", "Schleife"},
    {"Dot ring", "Punktring"},
    {"Styles", "Stile"},
    {"Classic", "Klassisch"},
    {"Competitive", "Turnier"},
    {"Pro dot", "Profi-Punkt"},
    {"Sniper", "Scharfschütze"},
    {"Love", "Liebe"},
    {"Sakura", "Sakura"},
    {"Starlight", "Sternenlicht"},
    {"Minimal", "Minimal"},
    {"All four", "Alle vier"},
    {"No top", "Ohne oben"},
    {"No bottom", "Ohne unten"},
    {"Sideways", "Seitlich"},
    {"Up and down", "Hoch und runter"},
    {"Round", "Rund"},
    {"Filled", "Gefüllt"},
    {"Sideways length", "Länge seitlich"},
    {"Distance", "Abstand"},
    {"Own length up and down", "Eigene Länge oben und unten"},
    {"Up and down length", "Länge oben und unten"},
    {"Below the middle", "Unter der Mitte"},
    {"Gap between arcs", "Lücke zwischen den Bögen"},
    {"Points", "Zacken"},
    {"Petals", "Blütenblätter"},
    {"Dots", "Punkte"},
    {"Arcs", "Bögen"},
    {"Sharpness", "Spitze"},
    {"Roundness", "Rundung"},
    {"Center dot size", "Größe des Mittelpunkts"},
    {"Up to 3 pixels a dot is always square, the sharpest it gets.",
     "Bis 3 Pixel ist ein Punkt immer eckig, so ist er am schärfsten."},
    {"Center dot opacity", "Deckkraft des Mittelpunkts"},
    {"Own center dot color", "Eigene Farbe für den Mittelpunkt"},
    {"Outer lines", "Äußere Linien"},
    {"Outer length", "Äußere Länge"},
    {"Outer thickness", "Äußere Dicke"},
    {"Outer gap", "Äußere Lücke"},
    {"Outer opacity", "Äußere Deckkraft"},
    {"A second set of arms past the first, like in tactical shooters.",
     "Ein zweites Paar Arme hinter dem ersten, wie in taktischen Shootern."},
    {"Edges and glow", "Kanten und Leuchten"},
    {"Smooth edges", "Weiche Kanten"},
    {"Hard pixels like the game's own crosshair.", "Harte Pixel wie beim Fadenkreuz des Spiels."},
    {"Outline opacity", "Deckkraft des Rands"},
    {"Glow", "Leuchten"},
    {"Glow size", "Größe des Leuchtens"},
    {"Glow strength", "Stärke des Leuchtens"},
    {"Own glow color", "Eigene Farbe fürs Leuchten"},
    {"Overall size", "Gesamtgröße"},
    {"Pulse strength", "Stärke des Pulsierens"},
    {"Your own crosshair, exactly in the middle: 23 shapes, pixel art or a PNG, each with its own sizes, outline, "
     "glow, centre dot, outer lines and colors. It shows up only when the game would draw its own.",
     "Dein eigenes Fadenkreuz, genau in der Mitte: 23 Formen, Pixel-Art oder ein PNG, jede mit eigenen Größen, Rand, "
     "Leuchten, Mittelpunkt, äußeren Linien und Farben. Es erscheint nur, wenn das Spiel sein eigenes zeichnen würde."},
    {"Press on the picture to try the click effects.", "Drück auf das Bild, um die Klick-Effekte auszuprobieren."},
    {"Length", "Länge"},
    {"Radius", "Radius"},
    {"Size", "Größe"},
    {"Thickness", "Dicke"},
    {"Gap", "Lücke"},
    {"Center dot", "Mittelpunkt"},
    {"Dot size", "Punktgröße"},
    {"Outline", "Rand"},
    {"Outline width", "Randdicke"},
    {"Pixel size", "Pixelgröße"},
    {"On screen: {} x {} pixels", "Auf dem Bildschirm: {} x {} Pixel"},
    {"Left click paints, right click erases.", "Linksklick malt, Rechtsklick löscht."},
    {"Main color", "Hauptfarbe"},
    {"Second color", "Zweitfarbe"},
    {"Plus", "Plus"},
    {"Ring", "Ring"},
    {"X", "X"},
    {"Clear", "Leeren"},
    {"Mirror", "Spiegeln"},
    {"Up", "Hoch"},
    {"Down", "Runter"},
    {"Left", "Links"},
    {"Right", "Rechts"},
    {"Copy code", "Code kopieren"},
    {"Paste code", "Code einfügen"},
    {"Save as PNG", "Als PNG speichern"},
    {"Code copied.", "Code kopiert."},
    {"The clipboard holds no crosshair code.", "In der Zwischenablage ist kein Fadenkreuz-Code."},
    {"Could not save the crosshair.", "Das Fadenkreuz konnte nicht gespeichert werden."},
    {"Saved as {}. You find it under PNG image.", "Als {} gespeichert. Du findest es unter PNG-Bild."},
    {"Image pixel size", "Pixelgröße des Bildes"},
    {"Tint with the crosshair color", "Mit der Fadenkreuz-Farbe einfärben"},
    {"Saved crosshairs", "Gespeicherte Fadenkreuze"},
    {"None yet. Save your pixel art as a PNG, or put PNG files of up to 64 pixels into the crosshairs folder.",
     "Noch keine. Speichere deine Pixel-Art als PNG oder lege PNG-Dateien bis 64 Pixel in den Ordner crosshairs."},
    {"in use", "aktiv"},
    {"use", "benutzen"},
    {"Open folder", "Ordner öffnen"},
    {"Color", "Farbe"},
    {"Rainbow", "Regenbogen"},
    {"Rainbow speed", "Regenbogen-Tempo"},
    {"Opacity", "Deckkraft"},
    {"Invert like vanilla", "Invertieren wie Vanilla"},
    {"Not for PNG images.", "Nicht für PNG-Bilder."},
    {"Like the game's crosshair: it inverts the colors under it, so it shows on light and dark backgrounds.",
     "Wie das Fadenkreuz des Spiels: es kehrt die Farben darunter um und ist so auf hellem und dunklem Grund zu sehen."},
    {"Color on target", "Farbe auf Ziel"},
    {"Needs the player tick, which is missing on this Minecraft version.",
     "Braucht den Spieler-Tick, und der fehlt auf dieser Minecraft-Version."},
    {"While a player or mob in hitting range is under the crosshair.",
     "Solange ein Spieler oder Mob in Schlagreichweite unter dem Fadenkreuz ist."},
    {"Clicking", "Klicken"},
    {"Color while clicking", "Farbe beim Klicken"},
    {"Also the second color of your pixel art.", "Auch die Zweitfarbe deiner Pixel-Art."},
    {"Pulse while clicking", "Pulsieren beim Klicken"},
    {"Movement", "Bewegung"},
    {"Dynamic (walking, jumping, sneaking)", "Dynamisch (Laufen, Springen, Schleichen)"},
    {"Spread while walking", "Aufweiten beim Laufen"},
    {"Spread while jumping", "Aufweiten beim Springen"},
    {"Shrink while sneaking", "Zusammenziehen beim Schleichen"},
    {"Spread while clicking", "Aufweiten beim Klicken"},
    {"Reads W, A, S, D, Space and Left Shift, only while you play.",
     "Liest W, A, S, D, Leertaste und linke Umschalttaste, nur während du spielst."},
    {"Position", "Position"},
    {"Rotation", "Drehung"},
    {"Constant spin", "Dauerdrehung"},
    {"Spin speed", "Drehtempo"},
    {"Offset X", "Versatz X"},
    {"Offset Y", "Versatz Y"},
    {"Shape", "Form"},
    {"none right now", "gerade keins"},
    {"replaced, target in sight", "ersetzt, Ziel im Blick"},
    {"replaced", "ersetzt"},
    {"In game", "Im Spiel"},
    {"If {} has its own crosshair on, turn it off there, or the two get in each other's way.",
     "Hat {} ein eigenes Fadenkreuz an, schalte es dort aus, sonst kommen sich die beiden in die Quere."},
};
static const i18n::Table table(german);
