#include "Crosshair.hpp"
#include "core/Guard.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "game/Gui.hpp"
#include "game/Memory.hpp"
#include "game/Options.hpp"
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
constexpr const char* shapeNames[] = {"Cross", "Dot", "Circle", "Cross + Dot", "T", "Heart",
                                      "Square", "Diamond", "Triangle", "Pixel art", "PNG image"};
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
        drawHooked = hook::install("drawTextureRect", reinterpret_cast<void*>(helper), draw, &originalDraw);
    else
        logger::warn("crosshair: signature drawTextureRect missing, the game's own crosshair checks are skipped");
    renderHooked = hook::install("HudCursorRenderer::render", reinterpret_cast<void*>(target), render, &originalRender);
    if (!renderHooked && drawHooked) {
        hook::remove(reinterpret_cast<void*>(helper));
        drawHooked = false;
    }
    if (renderHooked) logger::info("crosshair hook installed");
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

bool rounded(int shape) { return shape == Crosshair::Heart || shape == Crosshair::Diamond || shape == Crosshair::Triangle; }

bool dotless(int shape) {
    return shape == Crosshair::Dot || shape == Crosshair::CrossDot || shape == Crosshair::Pixels || shape == Crosshair::Picture;
}

// pixel exact rects; rotated and round shapes are drawn smooth instead
bool crisp(const Style& st, const Frame& f) { return f.angle == 0.f && !rounded(st.shape); }

bool invertible(int shape, bool turned) { return !turned && !rounded(shape) && shape != Crosshair::Picture; }

struct Box {
    float x0, y0, x1, y1;
};

struct Boxes {
    std::array<Box, 6> at{};
    int count = 0;

    void add(float x0, float y0, float x1, float y1) { at[size_t(count++)] = {x0, y0, x1, y1}; }

    bool contains(float x, float y) const {
        for (int i = 0; i < count; i++) {
            const Box& b = at[size_t(i)];
            if (x > b.x0 && x < b.x1 && y > b.y0 && y < b.y1) return true;
        }
        return false;
    }

    Boxes grown(float by) const {
        Boxes out = *this;
        for (int i = 0; i < count; i++) {
            Box& b = out.at[size_t(i)];
            b = {b.x0 - by, b.y0 - by, b.x1 + by, b.y1 + by};
        }
        return out;
    }
};

struct Edges {
    std::array<float, 24> at{};
    int count = 0;

    void add(float v) { at[size_t(count++)] = v; }

    void sort() {
        std::sort(at.begin(), at.begin() + count);
        count = int(std::unique(at.begin(), at.begin() + count) - at.begin());
    }

    float operator[](int i) const { return at[size_t(i)]; }
};

// What `cover` reaches and `cut` leaves open, as one rect per band and run. No pixel gets drawn twice, so a
// see-through crosshair keeps one even shade and its outline never shows through the fill.
void fill(ImDrawList* d, const Boxes& cover, const Boxes& cut, ImU32 color) {
    Edges xs, ys;
    for (const Boxes* set : {&cover, &cut})
        for (int i = 0; i < set->count; i++) {
            const Box& b = set->at[size_t(i)];
            xs.add(b.x0);
            xs.add(b.x1);
            ys.add(b.y0);
            ys.add(b.y1);
        }
    xs.sort();
    ys.sort();
    for (int j = 0; j + 1 < ys.count; j++) {
        float y = (ys[j] + ys[j + 1]) * 0.5f;
        int run = -1;
        for (int i = 0; i + 1 < xs.count; i++) {
            float x = (xs[i] + xs[i + 1]) * 0.5f;
            bool in = cover.contains(x, y) && !cut.contains(x, y);
            if (in && run < 0) run = i;
            if (!in && run >= 0) {
                d->AddRectFilled({xs[run], ys[j]}, {xs[i], ys[j + 1]}, color);
                run = -1;
            }
        }
        if (run >= 0) d->AddRectFilled({xs[run], ys[j]}, {xs[xs.count - 1], ys[j + 1]}, color);
    }
}

// the pixels of row y whose centres lie within radius r, as [x0, x1)
bool chord(ImVec2 c, float r, float y, float& x0, float& x1) {
    float dy = y + 0.5f - c.y;
    if (std::fabs(dy) >= r) return false;
    float half = std::sqrt(r * r - dy * dy);
    x0 = std::ceil(c.x - half - 0.5f);
    x1 = std::floor(c.x + half - 0.5f) + 1.f;
    return x1 > x0;
}

// the pixels between two radii, row by row, so a ring is as sharp as the bars and its outline never overlaps it
void ring(ImDrawList* d, ImVec2 c, float inner, float outer, ImU32 color) {
    for (int row = int(std::floor(c.y - outer)); row < int(std::ceil(c.y + outer)); row++) {
        float y = float(row), o0, o1, i0, i1;
        if (!chord(c, outer, y, o0, o1)) continue;
        if (!chord(c, inner, y, i0, i1)) {
            d->AddRectFilled({o0, y}, {o1, y + 1.f}, color);
            continue;
        }
        if (i0 > o0) d->AddRectFilled({o0, y}, {i0, y + 1.f}, color);
        if (o1 > i1) d->AddRectFilled({i1, y}, {o1, y + 1.f}, color);
    }
}

void disc(ImDrawList* d, ImVec2 c, float diameter, float edge, ImU32 color, ImU32 dark) {
    float r = diameter * 0.5f;
    ImVec2 m{std::floor(c.x - r) + r, std::floor(c.y - r) + r};
    if (edge > 0.f) ring(d, m, r, r + edge, dark);
    ring(d, m, 0.f, r, color);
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

void drawGrid(const Pen& pen, const Style& st, const Frame& f, bool exact) {
    if (st.grid.size() != size_t(cells * cells)) return;
    float cs = float(st.cell) * f.k * (1.f + f.spread * 0.05f);
    if (exact) cs = std::max(1.f, std::round(cs));
    float half = cs * float(cells) * 0.5f, edge = f.outline ? std::max(1.f, std::round(float(st.outlineWidth) * f.k)) : 0.f;
    ImVec2 origin{f.centre.x - half, f.centre.y - half};
    if (exact) origin = {std::floor(origin.x), std::floor(origin.y)};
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
    if (exact) origin = {std::floor(origin.x), std::floor(origin.y)};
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

// The bars start on whole pixels, so the cross is symmetric around its middle for any thickness; with an odd
// thickness that middle sits half a pixel off the exact centre, which no pixel grid avoids.
void crispShape(ImDrawList* d, const Style& st, const Frame& f, const img::Image* pic) {
    auto px = [&](float v) { return std::max(1.f, std::round(v * f.k)); };
    float t = px(float(st.thickness)), len = px(float(st.length) * f.grow), e = f.outline ? px(float(st.outlineWidth)) : 0.f;
    float gap = std::max(0.f, std::round((float(st.gap) + f.spread) * f.k)), dot = px(float(st.dot));
    float x = std::floor(f.centre.x - t * 0.5f), y = std::floor(f.centre.y - t * 0.5f);
    ImVec2 mid{x + t * 0.5f, y + t * 0.5f};
    Pen pen{d, f.centre};
    switch (st.shape) {
    case Crosshair::Dot:
        return disc(d, f.centre, dot, e, f.color, f.dark);
    case Crosshair::Pixels:
        return drawGrid(pen, st, f, true);
    case Crosshair::Picture:
        return drawPicture(pen, st, f, pic, true);
    case Crosshair::Circle: {
        float r = std::max(1.f, len + std::round(f.spread * f.k));
        float inner = std::max(0.f, r - t * 0.5f), outer = r + t * 0.5f;
        if (e > 0.f) {
            ring(d, mid, outer, outer + e, f.dark);
            ring(d, mid, std::max(0.f, inner - e), inner, f.dark);
        }
        ring(d, mid, inner, outer, f.color);
        break;
    }
    case Crosshair::Square: {
        float h = std::max(t, std::round((float(st.length) * f.grow + f.spread) * f.k * 0.5f));
        float l = x - h, r = x + t + h, top = y - h, bottom = y + t + h;
        Boxes boxes;
        boxes.add(l, top, r, top + t);
        boxes.add(l, bottom - t, r, bottom);
        boxes.add(l, top + t, l + t, bottom - t);
        boxes.add(r - t, top + t, r, bottom - t);
        if (e > 0.f) fill(d, boxes.grown(e), boxes, f.dark);
        fill(d, boxes, {}, f.color);
        break;
    }
    default: {
        bool hasDot = st.shape == Crosshair::CrossDot || (st.centerDot && !dotless(st.shape));
        bool skipCenterForInvert = st.invert && gap == 0.f && hasDot && dot > t;
        bool skipDotForInvert = st.invert && gap == 0.f && hasDot && dot <= t;
        Boxes boxes;
        boxes.add(x - gap - len, y, x - gap, y + t);
        boxes.add(x + t + gap, y, x + t + gap + len, y + t);
        boxes.add(x, y + t + gap, x + t, y + t + gap + len);
        if (st.shape != Crosshair::Tee) boxes.add(x, y - gap - len, x + t, y - gap);
        if (gap == 0.f && !skipCenterForInvert) boxes.add(x, y, x + t, y + t);
        if (e > 0.f) fill(d, boxes.grown(e), boxes, f.dark);
        fill(d, boxes, {}, f.color);
        if (st.shape == Crosshair::CrossDot && !skipDotForInvert) disc(d, mid, dot, gap > 0.f ? e : 0.f, f.color, f.dark);
        if (st.centerDot && !dotless(st.shape) && !skipDotForInvert) disc(d, mid, dot, gap > 0.f ? e : 0.f, f.color, f.dark);
        return;
    }
    }
    if (st.centerDot && !dotless(st.shape)) disc(d, mid, dot, e, f.color, f.dark);
}

void polygon(const Pen& pen, int n, float radius, float start, float t, float edge, ImU32 color, ImU32 dark) {
    std::array<ImVec2, 4> pts{};
    for (int i = 0; i < n; i++) {
        float a = start + 6.2831853f * float(i) / float(n);
        pts[size_t(i)] = pen.at({pen.c.x + std::cos(a) * radius, pen.c.y + std::sin(a) * radius});
    }
    if (edge > 0.f) pen.d->AddPolyline(pts.data(), n, dark, ImDrawFlags_Closed, t + edge * 2.f);
    pen.d->AddPolyline(pts.data(), n, color, ImDrawFlags_Closed, t);
}

// The classic heart curve, 32 wide and 29 high, with its middle moved onto the centre. Its outline is a bigger heart
// underneath: a thick line would shoot spikes out of the two sharp points.
void heart(const Pen& pen, float width, float edge, ImU32 color, ImU32 dark) {
    constexpr int n = 48;
    auto fill = [&](float w, ImU32 c) {
        std::array<ImVec2, n> pts{};
        float k = w / 32.f;
        for (int i = 0; i < n; i++) {
            float a = 6.2831853f * float(i) / float(n), s = std::sin(a);
            float x = 16.f * s * s * s;
            float y = -(13.f * std::cos(a) - 5.f * std::cos(2.f * a) - 2.f * std::cos(3.f * a) - std::cos(4.f * a)) - 2.5f;
            pts[size_t(i)] = pen.at({pen.c.x + x * k, pen.c.y + y * k});
        }
        pen.d->AddConcavePolyFilled(pts.data(), n, c);
    };
    if (edge > 0.f) fill(width + edge * 2.6f, dark);
    fill(width, color);
}

void smoothShape(ImDrawList* d, const Style& st, const Frame& f, const img::Image* pic) {
    float k = f.k, t = std::max(1.f, float(st.thickness) * k), e = f.outline ? std::max(1.f, float(st.outlineWidth) * k) : 0.f;
    float size = std::max(1.f, (float(st.length) * f.grow + f.spread) * k), dot = std::max(1.f, float(st.dot) * k);
    float gap = std::max(0.f, (float(st.gap) + f.spread) * k), len = std::max(1.f, float(st.length) * f.grow * k);
    Pen pen{d, f.centre, std::sin(f.angle), std::cos(f.angle)};
    ImVec2 c = f.centre;
    auto round = [&](float r) {
        if (e > 0.f) d->AddCircleFilled(c, r + e, f.dark);
        d->AddCircleFilled(c, r, f.color);
    };
    switch (st.shape) {
    case Crosshair::Dot:
        return round(dot * 0.5f);
    case Crosshair::Pixels:
        return drawGrid(pen, st, f, false);
    case Crosshair::Picture:
        return drawPicture(pen, st, f, pic, false);
    case Crosshair::Circle:
        if (e > 0.f) d->AddCircle(c, size, f.dark, 0, t + e * 2.f);
        d->AddCircle(c, size, f.color, 0, t);
        break;
    case Crosshair::Heart:
        heart(pen, size * 1.44f, e, f.color, f.dark);
        break;
    case Crosshair::Square:
        polygon(pen, 4, size * 0.7f, 0.7853982f, t, e, f.color, f.dark);
        break;
    case Crosshair::Diamond:
        polygon(pen, 4, size * 0.8f, 0.f, t, e, f.color, f.dark);
        break;
    case Crosshair::Triangle:
        polygon(pen, 3, size * 0.8f, -1.5707963f, t, e, f.color, f.dark);
        break;
    default: {
        float h = t * 0.5f, in = h + gap;
        std::array<Box, 5> bars{};
        int count = 0;
        bars[size_t(count++)] = {c.x - in - len, c.y - h, c.x - in, c.y + h};
        bars[size_t(count++)] = {c.x + in, c.y - h, c.x + in + len, c.y + h};
        bars[size_t(count++)] = {c.x - h, c.y + in, c.x + h, c.y + in + len};
        if (st.shape != Crosshair::Tee) bars[size_t(count++)] = {c.x - h, c.y - in - len, c.x + h, c.y - in};
        if (gap <= 0.f) bars[size_t(count++)] = {c.x - h, c.y - h, c.x + h, c.y + h};
        if (e > 0.f)
            for (int i = 0; i < count; i++) pen.rect(bars[size_t(i)].x0 - e, bars[size_t(i)].y0 - e, bars[size_t(i)].x1 + e, bars[size_t(i)].y1 + e, f.dark);
        for (int i = 0; i < count; i++) pen.rect(bars[size_t(i)].x0, bars[size_t(i)].y0, bars[size_t(i)].x1, bars[size_t(i)].y1, f.color);
        if (st.shape == Crosshair::CrossDot) round(dot * 0.5f);
    }
    }
    if (st.centerDot && !dotless(st.shape)) round(dot * 0.5f);
}

void drawShape(ImDrawList* d, const Style& st, const Frame& f, const img::Image* pic) {
    if (crisp(st, f)) crispShape(d, st, f, pic);
    else smoothShape(d, st, f, pic);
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

void openFolder() {
    std::error_code ec;
    std::filesystem::create_directories(folder(), ec);
    std::wstring cmd = L"explorer.exe \"" + folder().wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

}

Crosshair::Crosshair()
    : Module("Custom Crosshair",
             "Swaps the game's crosshair for your own: cross, dot, circle, T, heart, square, diamond, triangle, your own "
             "pixel art or a PNG. With outline, rainbow, click color and pulse, spread while moving, rotation and spin. "
             "It shows up exactly when and where the game would draw its own.") {
    present("Custom Crosshair", "Visual", "crosshair", "Your own crosshair: shapes, pixel art or a PNG.");
    auto& s = settings();
    Style d;
    auto num = [&](const char* key, int fallback, int lo, int hi) { return std::clamp(config::read(s, key, fallback), lo, hi); };
    auto real = [&](const char* key, float fallback, float lo, float hi) { return std::clamp(config::read(s, key, fallback), lo, hi); };
    auto flag = [&](const char* key, bool fallback) { return config::read(s, key, fallback); };
    auto text = [&](const char* key) { return config::read(s, key, std::string()); };
    style_.shape = num("shape", d.shape, 0, ShapeCount - 1);
    style_.length = num("length", d.length, 1, 30);
    style_.thickness = num("thickness", d.thickness, 1, 8);
    style_.gap = num("gap", d.gap, 0, 20);
    style_.dot = num("dot", d.dot, 1, 12);
    style_.centerDot = flag("centerDot", d.centerDot);
    style_.outline = flag("outline", d.outline);
    style_.outlineWidth = num("outlineWidth", d.outlineWidth, 1, 4);
    style_.outlineColor = num("outlineColor", d.outlineColor, 0, paletteSize - 1);
    style_.color = num("color", d.color, 0, paletteSize - 1);
    style_.opacity = num("opacity", d.opacity, 10, 100);
    style_.rainbow = flag("rainbow", d.rainbow);
    style_.rainbowSpeed = real("rainbowSpeed", d.rainbowSpeed, 0.1f, 5.f);
    style_.clickColor = flag("clickColor", d.clickColor);
    style_.second = num("second", d.second, 0, paletteSize - 1);
    style_.pulse = flag("pulse", d.pulse);
    style_.dynamic = flag("dynamic", d.dynamic);
    style_.moveSpread = num("moveSpread", d.moveSpread, 0, 16);
    style_.jumpSpread = num("jumpSpread", d.jumpSpread, 0, 16);
    style_.sneakShrink = num("sneakShrink", d.sneakShrink, 0, 8);
    style_.clickSpread = num("clickSpread", d.clickSpread, 0, 16);
    style_.target = flag("target", d.target);
    style_.targetColor = num("targetColor", d.targetColor, 0, paletteSize - 1);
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
    world::onTick([this](uintptr_t player) { tick(player); });
    dx::onDeviceLost(releaseGpu);
    install();
    owner = this;
}

Crosshair::~Crosshair() { owner = nullptr; }

bool Crosshair::available() const { return renderHooked; }

bool Crosshair::draws() const { return fresh_.load(std::memory_order_relaxed) || misses_ <= 2; }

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
    if (!enabled() || !style_.target) return;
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
    s["thickness"] = st.thickness;
    s["gap"] = st.gap;
    s["dot"] = st.dot;
    s["centerDot"] = st.centerDot;
    s["outline"] = st.outline;
    s["outlineWidth"] = st.outlineWidth;
    s["outlineColor"] = st.outlineColor;
    s["color"] = st.color;
    s["opacity"] = st.opacity;
    s["rainbow"] = st.rainbow;
    s["rainbowSpeed"] = st.rainbowSpeed;
    s["clickColor"] = st.clickColor;
    s["second"] = st.second;
    s["pulse"] = st.pulse;
    s["dynamic"] = st.dynamic;
    s["moveSpread"] = st.moveSpread;
    s["jumpSpread"] = st.jumpSpread;
    s["sneakShrink"] = st.sneakShrink;
    s["clickSpread"] = st.clickSpread;
    s["target"] = st.target;
    s["targetColor"] = st.targetColor;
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
    f.k = k;
    f.spread = spread_;
    f.grow = st.pulse ? 1.f + pulse_ * 0.25f : 1.f;
    f.angle = (float(st.rotation) + angle_) * degree;
    f.aim = st.target ? target : 0.f;
    f.alpha = float(st.opacity) / 100.f;
    ImVec4 base = st.rainbow ? rainbow(st.rainbowSpeed) : rgbOf(palette[st.color].rgb);
    if (f.aim > 0.f) base = mix(base, rgbOf(palette[st.targetColor].rgb), f.aim);
    if (st.clickColor) base = mix(base, rgbOf(palette[st.second].rgb), pulse_);
    f.color = shade(base, f.alpha);
    f.second = theme::rgba(palette[st.second].rgb, f.alpha);
    f.dark = theme::rgba(palette[st.outlineColor].rgb, f.alpha * 0.9f);
    f.black = theme::rgba(0x000000, f.alpha * 0.9f);
    f.outline = st.outline;
    return f;
}

const img::Image* Crosshair::picture() {
    if (style_.image != pictureFor_) {
        pictureFor_ = style_.image;
        picture_ = safeName(style_.image) ? loadPicture(folder() / logger::widen(style_.image)) : nullptr;
    }
    return picture_.get();
}

void Crosshair::paint(ImDrawList* d, const Frame& f) {
    const img::Image* pic = style_.shape == Picture ? picture() : nullptr;
    auto reset = ImGui::GetPlatformIO().DrawCallback_ResetRenderState;
    if (!style_.invert || !invertible(style_.shape, f.angle != 0.f) || !reset) return drawShape(d, style_, f, pic);
    if (f.aim < 1.f) {
        // the blend ignores vertex alpha, so the strength goes into the grey level; every shape here is plain rects,
        // without antialiased edges that would come out at full strength
        int grey = int((1.f - f.aim) * f.alpha * ImGui::GetStyle().Alpha * 255.f + 0.5f);
        Frame flat = f;
        flat.outline = false;
        flat.color = flat.second = flat.black = IM_COL32(grey, grey, grey, 255);
        d->AddCallback(invertOn, nullptr);
        drawShape(d, style_, flat, pic);
        d->AddCallback(reset, nullptr);
    }
    if (f.aim > 0.f) {
        Frame hit = f;
        hit.color = hit.second = hit.black = theme::rgba(palette[style_.targetColor].rgb, f.alpha * f.aim);
        hit.dark = theme::rgba(palette[style_.outlineColor].rgb, f.alpha * 0.9f * f.aim);
        drawShape(d, style_, hit, pic);
    }
}

// The game's UI pass and the overlay frame don't always land in the same order; two missed frames end it.
void Crosshair::onFrame(ImDrawList* draw) {
    if (fresh_.exchange(false)) misses_ = 0;
    else if (misses_ <= 2) misses_++;
    auto& io = ImGui::GetIO();
    target_ = approach(target_, onTarget() ? 1.f : 0.f, io.DeltaTime / 0.05f);
    animate(clicking());
    if (!showing()) return;
    ImVec2 c{x_.load(), y_.load()};
    bool known = c.x > 0.f && c.y > 0.f && c.x < io.DisplaySize.x && c.y < io.DisplaySize.y;
    if (!logged_) {
        logger::info("crosshair: replacing the game's crosshair, {}", known ? "centre from the game" : "centre of the window");
        logged_ = true;
    }
    paint(draw, frame(known ? c : io.DisplaySize * 0.5f, ui::scale(), target_));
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
    float r = std::round(10.f * sc), horizon = std::round(p.y + height * 0.68f), grass = std::round(5.f * sc);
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
    paint(d, f);
    d->PopClipRect();
    ImGui::Dummy({width, 4.f * sc});
    if (style_.clickColor || style_.pulse || (style_.dynamic && style_.clickSpread > 0))
        theme::hint("Press on the picture to try the click effects.");
}

void Crosshair::shapes() {
    float sc = ui::scale(), size = std::round(46.f * sc), gap = std::round(6.f * sc), r = std::round(8.f * sc);
    float width = std::floor(ImGui::GetContentRegionAvail().x);
    int perRow = std::max(1, int((width + gap) / (size + gap)));
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImVec2 at = ImGui::GetCursorScreenPos();
    at = {std::floor(at.x), std::floor(at.y)};
    for (int i = 0; i < ShapeCount; i++) {
        ImVec2 p{at.x + float(i % perRow) * (size + gap), at.y + float(i / perRow) * (size + gap)}, q{p.x + size, p.y + size};
        ImGui::SetCursorScreenPos(p);
        ImGui::PushID(i);
        bool pressed = ImGui::InvisibleButton("shape", {size, size});
        bool hover = ImGui::IsItemHovered();
        ImGui::PopID();
        bool on = style_.shape == i;
        d->AddRectFilled(p, q, on ? theme::accent(0.14f) : theme::raised(1.f), r);
        d->AddRect(p, q, on ? theme::accent(1.f) : hover ? theme::muted(0.35f) : theme::line(1.f), r, 0, on ? std::round(1.5f * sc) : 1.f);
        ImU32 ink = on ? theme::accent(1.f) : theme::text(hover ? 1.f : 0.78f);
        ImVec2 c{std::floor(p.x + size * 0.5f), std::floor(p.y + size * 0.5f)};
        if (i == Picture) {
            const img::Image* pic = picture();
            if (pic) thumb(d, *pic, c, size * 0.62f);
            else {
                ImFont* font = theme::regular();
                float fs = std::round(11.f * sc);
                ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0.f, "PNG");
                d->AddText(font, fs, {std::floor(c.x - ts.x * 0.5f), std::floor(c.y - ts.y * 0.5f)}, ink, "PNG");
            }
        } else {
            Style icon;
            icon.shape = i;
            icon.length = i == Heart ? 13 : i == Cross || i == CrossDot || i == Tee ? 8 : 11;
            icon.gap = 3;
            icon.dot = i == Dot ? 6 : 4;
            icon.cell = 2;
            icon.grid = style_.grid;
            Frame f;
            f.centre = c;
            f.k = sc;
            f.color = f.second = ink;
            f.dark = 0;
            f.outline = false;
            drawShape(d, icon, f, nullptr);
        }
        if (hover) ImGui::SetTooltip("%s", i18n::tr(shapeNames[i]));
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
    bool arms = s == Cross || s == CrossDot || s == Tee;
    bool outlined = s == Square || s == Diamond || s == Triangle;
    auto slider = [this](const char* label, int& value, int min, int max) {
        if (theme::slider(label, &value, min, max, "%d px")) save();
    };
    if (arms) slider("Length", style_.length, 1, 30);
    if (s == Circle) slider("Radius", style_.length, 1, 30);
    if (s == Heart || outlined) slider("Size", style_.length, 2, 30);
    if (arms || outlined || s == Circle) slider("Thickness", style_.thickness, 1, 8);
    if (arms) slider("Gap", style_.gap, 0, 20);
    if (!dotless(s) && theme::toggleRow("Center dot", style_.centerDot)) {
        style_.centerDot = !style_.centerDot;
        save();
    }
    if (s == Dot || s == CrossDot || (style_.centerDot && !dotless(s))) slider("Dot size", style_.dot, 1, 12);
    if (s == Pixels) editor();
    if (s == Picture) library();
    float sc = ui::scale();
    ImGui::Dummy({0.f, 4.f * sc});
    bool inverted = style_.invert && invertible(s, style_.rotation != 0 || style_.spin);
    ImVec2 row = ImGui::GetCursorScreenPos();
    if (theme::toggleRow("Outline", style_.outline, !inverted)) {
        style_.outline = !style_.outline;
        save();
    }
    if (!style_.outline || inverted) return;
    ImGui::SetCursorScreenPos({row.x, row.y + 26.f * sc});
    if (theme::swatches("outline", palette, style_.outlineColor)) save();
    ImGui::Dummy({0.f, 2.f * sc});
    slider("Outline width", style_.outlineWidth, 1, 4);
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
    if (theme::slider("Pixel size", &style_.cell, 1, 6, "%d px")) save();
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
    d->AddRectFilled(o, {o.x + side, o.y + side}, theme::raised(1.f), std::round(6.f * sc));
    ImVec2 mouse = ImGui::GetIO().MousePos;
    int mx = int(std::floor((mouse.x - o.x) / cs)), my = int(std::floor((mouse.y - o.y) / cs));
    bool inside = mx >= 0 && my >= 0 && mx < cells && my < cells;
    auto cellColor = [&](char v) {
        if (v == '2') return theme::rgba(palette[style_.second].rgb, 1.f);
        if (v == '3') return theme::rgba(0x000000, 1.f);
        return theme::rgba(palette[style_.color].rgb, 1.f);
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
        unsigned rgb = v == '2' ? palette[style_.second].rgb : v == '3' ? 0x000000 : palette[style_.color].rgb;
        img.rgba[i * 4] = uint8_t(rgb >> 16);
        img.rgba[i * 4 + 1] = uint8_t(rgb >> 8);
        img.rgba[i * 4 + 2] = uint8_t(rgb);
        img.rgba[i * 4 + 3] = 255;
    }
    std::error_code ec;
    std::filesystem::create_directories(folder(), ec);
    std::string name;
    for (int n = 1; n < 1000 && name.empty(); n++) {
        std::string next = "crosshair-" + std::to_string(n) + ".png";
        if (!std::filesystem::exists(folder() / next, ec)) name = next;
    }
    std::string png = img::encodePng(img);
    if (name.empty() || png.empty()) {
        status_ = i18n::tr("Could not save the crosshair.");
        return;
    }
    std::ofstream out(folder() / name, std::ios::binary);
    if (!out.write(png.data(), std::streamsize(png.size()))) {
        status_ = i18n::tr("Could not save the crosshair.");
        return;
    }
    out.close();
    status_ = i18n::fmt("Saved as {}. You find it under PNG image.", name);
    scan(true);
}

void Crosshair::scan(bool now) {
    ULONGLONG t = GetTickCount64();
    if (!now && scannedAt_ && t - scannedAt_ < 1500) return;
    scannedAt_ = t;
    std::map<std::string, Saved> found;
    std::map<std::string, std::filesystem::file_time_type> brokenNow;
    std::error_code ec;
    for (auto it = std::filesystem::directory_iterator(folder(), ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        if (found.size() >= maxSaved) break;
        const auto& path = it->path();
        std::string name = logger::narrow(path.filename().wstring());
        if (!safeName(name) || !it->is_regular_file(ec)) continue;
        auto at = it->last_write_time(ec);
        auto old = saved_.find(name);
        if (old != saved_.end() && old->second.at == at) {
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
    saved_ = std::move(found);
    broken_ = std::move(brokenNow);
    if (auto in = saved_.find(style_.image); in != saved_.end()) picture_ = in->second.image;
}

// saved crosshairs are plain PNG files, so ones drawn elsewhere can go into the folder too
void Crosshair::library() {
    float sc = ui::scale();
    scan(false);
    if (theme::sliderf("Image pixel size", &style_.imageScale, 0.25f, 6.f, 0.25f, 1.f, "%.2f")) save();
    if (theme::toggleRow("Tint with the crosshair color", style_.tint)) {
        style_.tint = !style_.tint;
        save();
    }
    theme::heading("Saved crosshairs");
    if (saved_.empty()) theme::hint("None yet. Save your pixel art as a PNG, or put PNG files of up to 64 pixels into the crosshairs folder.");
    ImDrawList* d = ImGui::GetWindowDrawList();
    float width = std::floor(ImGui::GetContentRegionAvail().x), height = std::round(36.f * sc), r = std::round(8.f * sc);
    for (const auto& [name, entry] : saved_) {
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
        d->AddRectFilled(b, {b.x + box, b.y + box}, theme::raised(1.f), std::round(6.f * sc));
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
    if (theme::swatches("color", palette, style_.color, !style_.invert && !style_.rainbow)) save();
    ImGui::Dummy({0.f, 2.f * sc});
    if (theme::toggleRow("Rainbow", style_.rainbow, !style_.invert)) {
        style_.rainbow = !style_.rainbow;
        save();
    }
    if (style_.rainbow && !style_.invert && theme::sliderf("Rainbow speed", &style_.rainbowSpeed, 0.1f, 5.f, 0.1f, 1.f, "%.1f")) save();
    if (theme::slider("Opacity", &style_.opacity, 10, 100, "%d %%")) save();
    bool canInvert = invertible(style_.shape, style_.rotation != 0 || style_.spin);
    if (theme::toggleRow("Invert like vanilla", style_.invert && canInvert, canInvert)) {
        style_.invert = !style_.invert;
        save();
    }
    if (!canInvert) theme::hint("Only for the plain shapes without rotation.");
    else if (style_.invert) theme::hint("Like the game's crosshair: it inverts the colors under it, so it shows on light and dark backgrounds.");
    ImGui::Dummy({0.f, 4.f * sc});
    bool aim = world::hooked();
    ImVec2 row = ImGui::GetCursorScreenPos();
    if (theme::toggleRow("Color on target", style_.target && aim, aim)) {
        style_.target = !style_.target;
        save();
    }
    if (!aim) {
        theme::hint("Needs the player tick, which is missing on this Minecraft version.");
        return;
    }
    if (!style_.target) return;
    ImGui::SetCursorScreenPos({row.x, row.y + 26.f * sc});
    if (theme::swatches("target", palette, style_.targetColor)) save();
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
        if (theme::swatches("second", palette, style_.second)) save();
        ImGui::Dummy({0.f, 2.f * sc});
        if (style_.shape == Pixels) theme::hint("Also the second color of your pixel art.");
    }
    if (theme::toggleRow("Pulse while clicking", style_.pulse)) {
        style_.pulse = !style_.pulse;
        save();
    }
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
    preview();
    ImGui::Dummy({0.f, 4.f * sc});
    theme::heading("Shape");
    shapes();
    ImGui::Dummy({0.f, 6.f * sc});
    sizes();
    ImGui::Dummy({0.f, 6.f * sc});
    colors();
    ImGui::Dummy({0.f, 6.f * sc});
    clicks();
    ImGui::Dummy({0.f, 6.f * sc});
    motion();
    ImGui::Dummy({0.f, 6.f * sc});
    const char* now = !showing() ? "none right now" : style_.target && onTarget() ? "replaced, target in sight" : "replaced";
    theme::stat("In game", i18n::tr(now));
    theme::hint("If OderSo has its own crosshair on, turn it off there, or the two get in each other's way.");
}

static const i18n::Entry german[] = {
    {"Your own crosshair: shapes, pixel art or a PNG.", "Dein eigenes Fadenkreuz: Formen, Pixel-Art oder ein PNG."},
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
    {"Swaps the game's crosshair for your own: cross, dot, circle, T, heart, square, diamond, triangle, your own "
     "pixel art or a PNG. With outline, rainbow, click color and pulse, spread while moving, rotation and spin. "
     "It shows up exactly when and where the game would draw its own.",
     "Ersetzt das Fadenkreuz des Spiels durch dein eigenes: Kreuz, Punkt, Kreis, T, Herz, Quadrat, Raute, Dreieck, "
     "deine eigene Pixel-Art oder ein PNG. Mit Rand, Regenbogen, Klickfarbe und Pulsieren, Aufweiten beim Bewegen, "
     "Drehung und Dauerdrehung. Es erscheint genau dann und genau da, wo das Spiel sein eigenes zeichnen würde."},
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
    {"Only for the plain shapes without rotation.", "Nur für die schlichten Formen ohne Drehung."},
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
    {"If OderSo has its own crosshair on, turn it off there, or the two get in each other's way.",
     "Hat OderSo sein eigenes Fadenkreuz an, schalte es dort aus, sonst kommen sich die beiden in die Quere."},
};
static const i18n::Table table(german);
