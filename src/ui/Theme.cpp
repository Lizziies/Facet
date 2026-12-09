#include "Theme.hpp"
#include "Ui.hpp"
#include "core/Client.hpp"
#include "core/Config.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "hook/Dx.hpp"
#include "hook/GameInput.hpp"
#include "hook/Input.hpp"
#include "Icons.hpp"
#include "Logo.hpp"
#include "core/Image.hpp"

#include <imgui_internal.h>
#include "modules/Module.hpp"
#include "sig/Sigs.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#ifndef FACET_VERSION
#define FACET_VERSION "dev"
#endif

namespace theme {

namespace {

ImFont* fontRegular = nullptr;
ImFont* fontBold = nullptr;
// the loader's fonts, embedded in Facet.rc, for the menu and welcome card
ImFont* fontBrand = nullptr;
ImFont* fontBrandBold = nullptr;
ImFont* fontMono = nullptr;

constexpr unsigned base = 0x141215, hover = 0x1A181C, chip = 0x1F1C21, chipHover = 0x26232A, chipHeld = 0x2C2930;
constexpr unsigned hairline = 0x2A272D, edge = 0x3A363D, track = 0x2E2B31, trackHover = 0x38353B;
constexpr unsigned ink = 0xEDEAEE, grey = 0x9C969F, dim = 0x77717A, dimHover = 0x8E8891;
constexpr unsigned side = 0x110F12, soft = 0xCFC9D2, offPill = 0x29262C, cardHover = 0x242127, iconBox = 0x17151A;

// ImGui sizes a font by ascent plus descent; for Segoe UI that is about 1.33 times the em size
constexpr float tiny = 12.5f, note = 13.5f, body = 15.f, strong = 16.f, large = 22.f;
constexpr float leading = 1.3f;

ImU32 mix(ImU32 a, ImU32 b, float t) {
    ImVec4 x = ImGui::ColorConvertU32ToFloat4(a), y = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32({x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t, x.w + (y.w - x.w) * t});
}

ImVec4 vec4(unsigned hex) { return ImGui::ColorConvertU32ToFloat4(IM_COL32((hex >> 16) & 0xFF, (hex >> 8) & 0xFF, hex & 0xFF, 0xFF)); }

ImFont* loadFont(std::initializer_list<const wchar_t*> names) {
    wchar_t windows[MAX_PATH]{};
    if (!GetWindowsDirectoryW(windows, MAX_PATH)) return nullptr;
    for (auto* name : names) {
        auto path = std::filesystem::path(windows) / L"Fonts" / name;
        std::error_code ec;
        if (std::filesystem::exists(path, ec))
            if (auto* f = ImGui::GetIO().Fonts->AddFontFromFileTTF(logger::narrow(path.wstring()).c_str(), 16.f)) return f;
    }
    return nullptr;
}

ImFont* embeddedFont(int id) {
    HMODULE self = client::module();
    HRSRC r = FindResourceW(self, MAKEINTRESOURCEW(id), RT_RCDATA);
    HGLOBAL g = r ? LoadResource(self, r) : nullptr;
    void* data = g ? LockResource(g) : nullptr;
    if (!data) return nullptr;
    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = false;
    return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(data, int(SizeofResource(self, r)), 16.f, &cfg);
}

float s() { return ui::scale(); }

ImVec2 snap(ImVec2 v) { return {std::floor(v.x), std::floor(v.y)}; }

ImVec2 measure(ImFont* f, float size, std::string_view t) { return f->CalcTextSizeA(size, FLT_MAX, 0.f, t.data(), t.data() + t.size()); }

void textAt(ImDrawList* d, ImFont* f, float size, ImVec2 p, ImU32 c, std::string_view t) {
    d->AddText(f, size, p, c, t.data(), t.data() + t.size());
}

void hline(ImDrawList* d, float x0, float x1, float y, ImU32 c) { d->AddRectFilled({x0, std::floor(y)}, {x1, std::floor(y) + 1.f}, c); }

void vline(ImDrawList* d, float x, float y0, float y1, ImU32 c) { d->AddRectFilled({std::floor(x), y0}, {std::floor(x) + 1.f, y1}, c); }

// ImGui wraps text at the font's own line height, which is too tight for running text
void paragraph(std::string_view t, ImU32 c, float size, ImFont* font = nullptr) {
    ImFont* f = font ? font : fontRegular;
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float width = std::max(ImGui::GetContentRegionAvail().x, size);
    float lineH = std::round(size * leading), y = p.y;
    const char* at = t.data();
    const char* end = at + t.size();
    while (at < end) {
        const char* cut = f->CalcWordWrapPosition(size, at, end, width);
        d->AddText(f, size, {p.x, std::round(y + (lineH - size) * 0.5f)}, c, at, cut);
        y += lineH;
        const char* next = cut;
        while (next < end && *next == ' ') next++;
        if (next < end && *next == '\n') next++;
        if (next == at) break;
        at = next;
    }
    ImGui::Dummy({width, y - p.y});
}

void divider() {
    ImGui::Spacing();
    ImVec2 c = ImGui::GetCursorScreenPos();
    hline(ImGui::GetWindowDrawList(), c.x, c.x + ImGui::GetContentRegionAvail().x, c.y, line(1.f));
    ImGui::Dummy({0.f, 1.f});
    ImGui::Spacing();
}

void diamond(ImDrawList* d, ImVec2 c, float r, ImU32 col) { d->AddQuadFilled({c.x, c.y - r}, {c.x + r, c.y}, {c.x, c.y + r}, {c.x - r, c.y}, col); }

std::string keyName(int vk) {
    switch (vk) {
    case VK_RSHIFT: return i18n::tr("Right Shift");
    case VK_LSHIFT: return i18n::tr("Left Shift");
    case VK_RCONTROL: return i18n::tr("Right Ctrl");
    case VK_LCONTROL: return i18n::tr("Left Ctrl");
    case VK_RMENU: return i18n::tr("Right Alt");
    case VK_LMENU: return "Alt";
    case VK_INSERT: return i18n::tr("Insert");
    case VK_DELETE: return i18n::tr("Delete");
    case VK_HOME: return i18n::tr("Home");
    case VK_END: return i18n::tr("End");
    case VK_PRIOR: return i18n::tr("Page Up");
    case VK_NEXT: return i18n::tr("Page Down");
    case VK_RETURN: return "Enter";
    case VK_BACK: return i18n::tr("Backspace");
    case VK_CAPITAL: return i18n::tr("Caps Lock");
    case VK_UP: return i18n::tr("Up Arrow");
    case VK_DOWN: return i18n::tr("Down Arrow");
    case VK_LEFT: return i18n::tr("Left Arrow");
    case VK_RIGHT: return i18n::tr("Right Arrow");
    }
    if (vk >= VK_F1 && vk <= VK_F24) return std::format("F{}", vk - VK_F1 + 1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return std::format("Num {}", vk - VK_NUMPAD0);
    wchar_t buf[64]{};
    LONG scan = LONG(MapVirtualKeyW(UINT(vk), MAPVK_VK_TO_VSC)) << 16;
    if (scan && GetKeyNameTextW(scan, buf, 64) > 0) return logger::narrow(buf);
    return i18n::fmt("Key {}", vk);
}

// OderSo: menu L, zoom C, freelook F, player list Tab, F3; Facet never takes those
const char* keyConflict(int vk) {
    static constexpr int oderSo[] = {'L', 'C', 'F', VK_TAB, VK_F3};
    static constexpr int game[] = {'W', 'A', 'S', 'D', 'E', 'Q', 'T', VK_SPACE, VK_LSHIFT, VK_LCONTROL, VK_RCONTROL,
                                   VK_LWIN, VK_RWIN, VK_ESCAPE, VK_RETURN, VK_BACK, VK_OEM_2, VK_F1, VK_F5, VK_F11};
    if (std::ranges::find(oderSo, vk) != std::end(oderSo)) return "OderSo already uses this key.";
    // the poll checks the menu key before Ctrl+End, so End as menu key would make unloading impossible
    if (vk == VK_END) return "Ctrl+End unloads Facet, so End can't open the menu.";
    if (std::ranges::find(game, vk) != std::end(game) || (vk >= '1' && vk <= '9')) return "You need this key in the game.";
    return nullptr;
}

std::atomic<int> pickedKey{-1};
const char* keyMessage = nullptr;
int selected = -2;
bool fadeAsked = false;
float fade = 1.f;

void onKey(int vk) { pickedKey = vk; }

void applyPickedKey() {
    int vk = pickedKey.exchange(-1);
    if (vk <= 0) return;
    keyMessage = keyConflict(vk);
    if (keyMessage) return;
    input::setMenuKey(vk);
    config::root()["menuKey"] = vk;
    config::touch();
}

constexpr const char* categories[] = {"All modules", "Crystal", "Totem", "Visual"};
constexpr int noPanel = -2, infoPanel = -1;
int category = 0;
char search[64]{};

ImTextureData* hero = nullptr;
bool heroTried = false;
std::mutex heroLock;
std::optional<img::Image> decodedHero;
bool heroDecoded = false;

std::optional<img::Image> decodeHeroResource() {
    HMODULE self = client::module();
    HRSRC r = FindResourceW(self, MAKEINTRESOURCEW(5), RT_RCDATA);
    HGLOBAL g = r ? LoadResource(self, r) : nullptr;
    auto* data = g ? static_cast<const uint8_t*>(LockResource(g)) : nullptr;
    if (!data) return std::nullopt;
    return img::decode({data, size_t(SizeofResource(self, r))});
}

void loadHero() {
    if (hero || heroTried) return;
    heroTried = true;
    std::optional<img::Image> image;
    {
        std::scoped_lock g(heroLock);
        if (heroDecoded) image = std::move(decodedHero);
    }
    if (!image) image = decodeHeroResource();
    if (!image) return;
    hero = IM_NEW(ImTextureData)();
    hero->Create(ImTextureFormat_RGBA32, image->width, image->height);
    std::memcpy(hero->GetPixels(), image->rgba.data(), image->rgba.size());
    hero->UseColors = true;
    ImGui::RegisterUserTexture(hero);
}

bool matches(Module* m) {
    if (category > 0 && m->category() != categories[category]) return false;
    if (!search[0]) return true;
    auto has = [](std::string_view hay) {
        std::string_view needle = search;
        auto low = [](char c) { return char(c >= 'A' && c <= 'Z' ? c + 32 : c); };
        auto it = std::search(hay.begin(), hay.end(), needle.begin(), needle.end(), [&](char a, char b) { return low(a) == low(b); });
        return it != hay.end();
    };
    return has(m->title()) || has(i18n::tr(m->blurb().c_str()));
}

void categoryIcon(ImDrawList* d, int index, ImVec2 c, float r, ImU32 col) {
    float sc = s();
    switch (index) {
    case 0:
        for (int i = 0; i < 4; i++) {
            ImVec2 a{c.x - r + float(i % 2) * (r + 1.5f * sc), c.y - r + float(i / 2) * (r + 1.5f * sc)};
            d->AddRectFilled(a, {a.x + r - 1.5f * sc, a.y + r - 1.5f * sc}, col, 1.5f * sc);
        }
        break;
    case 1: diamond(d, c, r, col); break;
    case 2: {
        ImVec2 pts[] = {{c.x, c.y - r}, {c.x + r * 0.85f, c.y - r * 0.6f}, {c.x + r * 0.8f, c.y + r * 0.1f},
                        {c.x, c.y + r},  {c.x - r * 0.8f, c.y + r * 0.1f},  {c.x - r * 0.85f, c.y - r * 0.6f}};
        d->AddPolyline(pts, 6, col, ImDrawFlags_Closed, 1.5f * sc);
        break;
    }
    default:
        d->AddEllipse(c, {r, r * 0.62f}, col, 0.f, 0, 1.5f * sc);
        d->AddCircleFilled(c, r * 0.32f, col);
    }
}

void gearIcon(ImDrawList* d, ImVec2 c, float r, ImU32 col) {
    float sc = s();
    d->AddCircle(c, r * 0.42f, col, 0, 1.4f * sc);
    for (int i = 0; i < 8; i++) {
        float a = float(i) * 3.14159265f / 4.f, cs = std::cos(a), sn = std::sin(a);
        d->AddLine({c.x + cs * r * 0.68f, c.y + sn * r * 0.68f}, {c.x + cs * r, c.y + sn * r}, col, 1.4f * sc);
    }
}

void cross(ImDrawList* d, ImVec2 c, float r, ImU32 col) {
    float w = 1.5f * s();
    d->AddLine({c.x - r, c.y - r}, {c.x + r, c.y + r}, col, w);
    d->AddLine({c.x - r, c.y + r}, {c.x + r, c.y - r}, col, w);
}

// the loader's crystal picture behind the wordmark, fading into the sidebar
void heroBlock(ImDrawList* d, ImVec2 a, ImVec2 b, float rounding) {
    float sc = s();
    loadHero();
    if (hero) {
        // the crystals sit right of the picture's middle, so the crop is moved over them
        float aspect = (b.x - a.x) / (b.y - a.y), h = 0.82f, w = h * aspect * float(hero->Height) / float(hero->Width);
        float u0 = 0.66f - w * 0.5f, v0 = 0.04f;
        d->AddImageRounded(hero->GetTexRef(), a, b, {u0, v0}, {u0 + w, v0 + h}, rgba(0xFFFFFF, 0.9f), rounding, ImDrawFlags_RoundCornersTopLeft);
    }
    float mid = a.y + (b.y - a.y) * 0.35f;
    d->AddRectFilledMultiColor({a.x, mid}, b, rgba(side, 0.f), rgba(side, 0.f), rgba(side, 1.f), rgba(side, 1.f));
    d->AddRectFilledMultiColor(a, {b.x, mid}, rgba(side, 0.25f), rgba(side, 0.25f), rgba(side, 0.f), rgba(side, 0.f));

    float lh = 27.f * sc;
    float lw = logo::width(lh);
    ImVec2 at = snap({(a.x + b.x - lw) * 0.5f, b.y - lh - 18.f * sc});
    logo::draw(d, at, lh, ImGui::GetStyle().Alpha, true);
    float vs = 11.f * sc;
    ImVec2 vt = measure(fontMono, vs, FACET_VERSION);
    textAt(d, fontMono, vs, snap({b.x - vt.x - 12.f * sc, a.y + 11.f * sc}), rgba(dim, 1.f), FACET_VERSION);
}

bool sideRow(const char* id, ImVec2 a, ImVec2 b, bool active) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(a);
    bool clicked = ImGui::InvisibleButton(id, b - a);
    if (active) d->AddRectFilled(a, b, raised(1.f), 8.f * sc);
    else if (ImGui::IsItemHovered()) d->AddRectFilled(a, b, rgba(hover, 1.f), 8.f * sc);
    if (active) {
        float mid = std::round((a.y + b.y) * 0.5f);
        d->AddRectFilled({a.x + 3.f * sc, mid - 7.f * sc}, {a.x + 6.f * sc, mid + 7.f * sc}, accent(1.f), 1.5f * sc);
    }
    return clicked;
}

void monoLine(ImDrawList* d, ImVec2 p, const std::string& label, const std::string& value, ImU32 valueColor) {
    float size = 11.5f * s();
    textAt(d, fontMono, size, p, rgba(dim, 1.f), "·");
    float x = p.x + measure(fontMono, size, "· ").x;
    textAt(d, fontMono, size, {x, p.y}, rgba(dim, 1.f), label);
    x += measure(fontMono, size, label).x + measure(fontMono, size, " ").x;
    textAt(d, fontMono, size, {x, p.y}, valueColor, value);
}

void sidebar(ImVec2 p, ImVec2 q, float rounding) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, q, rgba(side, 1.f), rounding, ImDrawFlags_RoundCornersLeft);
    heroBlock(d, p, {q.x, p.y + std::round(140.f * sc)}, rounding);
    vline(d, q.x, p.y + 1.f, q.y - 1.f, line(1.f));

    float x0 = p.x + 12.f * sc, x1 = q.x - 12.f * sc;
    float y = p.y + 152.f * sc;
    textAt(d, fontRegular, tiny * sc, snap({x0 + 12.f * sc, y}), rgba(dim, 1.f), i18n::tr("MODULES"));
    y += 24.f * sc;
    auto& list = modules::all();
    for (int i = 0; i < 4; i++) {
        int count = 0;
        for (auto* m : list) count += i == 0 || m->category() == categories[i];
        ImVec2 a{x0, y}, b{x1, y + 38.f * sc};
        ImGui::PushID(i);
        if (sideRow("category", a, b, category == i)) category = i;
        ImGui::PopID();
        bool on = category == i;
        float mid = std::round((a.y + b.y) * 0.5f);
        categoryIcon(d, i, {a.x + 22.f * sc, mid}, 6.5f * sc, on ? text(1.f) : muted(1.f));
        ImFont* f = on ? fontBold : fontRegular;
        float size = body * sc;
        textAt(d, f, size, snap({a.x + 40.f * sc, mid - size * 0.62f}), on ? text(1.f) : rgba(soft, 1.f), i18n::tr(categories[i]));
        std::string n = std::to_string(count);
        ImVec2 nt = measure(fontRegular, note * sc, n);
        textAt(d, fontRegular, note * sc, snap({b.x - 12.f * sc - nt.x, mid - nt.y * 0.5f}), rgba(dim, 1.f), n);
        y += 42.f * sc;
    }

    float rowH = 38.f * sc, lineH = std::round(11.5f * sc * 1.75f);
    ImVec2 ia{x0, q.y - 12.f * sc - rowH}, ib{x1, q.y - 12.f * sc};
    hline(d, x0, x1, ia.y - 8.f * sc, line(1.f));
    auto st = sigs::stats();
    bool ok = st.total && st.found == st.total;
    float ly = ia.y - 16.f * sc - lineH * 3.f;
    monoLine(d, snap({x0 + 12.f * sc, ly}), "minecraft", st.game.empty() ? "?" : st.game, rgba(soft, 1.f));
    monoLine(d, snap({x0 + 12.f * sc, ly + lineH}), i18n::tr("signatures"), std::format("{} / {}", st.found, st.total),
             ok ? rgba(soft, 1.f) : amber(1.f));
    std::string key = keyName(input::menuKey());
    std::ranges::transform(key, key.begin(), [](char c) { return char(c >= 'A' && c <= 'Z' ? c + 32 : c); });
    monoLine(d, snap({x0 + 12.f * sc, ly + lineH * 2.f}), key, i18n::tr("menu"), rgba(soft, 1.f));

    if (sideRow("info", ia, ib, selected == infoPanel)) selected = selected == infoPanel ? noPanel : infoPanel;
    float mid = std::round((ia.y + ib.y) * 0.5f);
    bool on = selected == infoPanel;
    gearIcon(d, {ia.x + 22.f * sc, mid}, 7.f * sc, on ? text(1.f) : muted(1.f));
    textAt(d, on ? fontBold : fontRegular, body * sc, snap({ia.x + 40.f * sc, mid - body * sc * 0.62f}), on ? text(1.f) : rgba(soft, 1.f),
           i18n::tr("Info & Key"));
}

// a wide pill that turns a module on and off, pink while it is on
bool pill(const char* id, ImVec2 a, ImVec2 b, Module* m) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(a);
    bool usable = m->available();
    bool clicked = ImGui::InvisibleButton(id, b - a) && usable;
    bool hot = usable && ImGui::IsItemHovered();
    float* t = ImGui::GetStateStorage()->GetFloatRef(ImGui::GetItemID(), m->enabled() ? 1.f : 0.f);
    float step = ImGui::GetIO().DeltaTime / 0.14f;
    *t = m->enabled() ? std::min(1.f, *t + step) : std::max(0.f, *t - step);
    float r = std::floor((b.y - a.y) * 0.5f);
    const char* label = i18n::tr(!usable ? "Not available" : m->enabled() ? "Enabled" : "Disabled");
    ImVec2 lt = measure(*t > 0.5f ? fontBold : fontRegular, note * sc, label);
    ImVec2 at = snap({(a.x + b.x - lt.x) * 0.5f, (a.y + b.y - lt.y) * 0.5f});
    if (!usable) {
        d->AddRect(a, b, rgba(edge, 1.f), r, 0, 1.f);
        textAt(d, fontRegular, note * sc, at, rgba(dim, 1.f), label);
        return false;
    }
    ImU32 off = rgba(hot ? chipHover : offPill, 1.f), onColor = hot ? accent2(1.f) : accent(1.f);
    d->AddRectFilled(a, b, mix(off, onColor, *t), r);
    textAt(d, *t > 0.5f ? fontBold : fontRegular, note * sc, at, mix(hot ? text(1.f) : muted(1.f), panel(1.f), *t), label);
    return clicked;
}

void card(Module* m, int index, ImVec2 a, ImVec2 b) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    bool picked = selected == index, usable = m->available();
    ImGui::PushID(index);
    ImGui::SetCursorScreenPos(a);
    ImGui::SetNextItemAllowOverlap();
    if (ImGui::InvisibleButton("card", b - a)) selected = picked ? noPanel : index;
    bool hot = ImGui::IsItemHovered();
    float r = 10.f * sc;
    d->AddRectFilled(a, b, rgba(hot && !picked ? cardHover : chip, 1.f), r);
    ImU32 border = picked ? accent(1.f) : m->enabled() ? accent(0.45f) : rgba(hairline, 1.f);
    d->AddRect(a, b, border, r, 0, picked ? 2.f * sc : 1.f);

    float pad = 12.f * sc, px = std::round(24.f * sc), box = std::round(px + 8.f * sc);
    ImVec2 ia = snap({a.x + pad, a.y + pad});
    d->AddRectFilled(ia, ia + ImVec2{box, box}, rgba(iconBox, 1.f), 8.f * sc);
    icons::draw(d, m->icon(), snap({ia.x + (box - px) * 0.5f, ia.y + (box - px) * 0.5f}), px, usable ? 1.f : 0.45f);

    float fh = 28.f * sc;
    ImVec2 fa{a.x + pad, b.y - pad - fh};
    float tx = ia.x + box + 10.f * sc, tw = std::max(1.f, b.x - pad - tx);
    d->PushClipRect({tx, a.y + pad * 0.5f}, {b.x - pad, std::max(a.y + pad, fa.y - 6.f * sc)}, true);
    textAt(d, fontBold, strong * sc, snap({tx, ia.y - 1.f * sc}), text(usable ? 1.f : 0.55f), m->title());
    float bs = 12.5f * sc;
    const char* blurb = usable ? i18n::tr(m->blurb().c_str()) : i18n::tr("Not available on this Minecraft version.");
    d->AddText(fontRegular, bs, snap({tx, ia.y + strong * sc + 4.f * sc}), muted(usable ? 1.f : 0.7f), blurb, nullptr, tw);
    d->PopClipRect();

    ImGui::SetCursorScreenPos(fa);
    ImGui::SetNextItemAllowOverlap();
    if (ImGui::InvisibleButton("gear", {fh, fh})) selected = picked ? noPanel : index;
    gearIcon(d, {fa.x + fh * 0.5f, fa.y + fh * 0.5f}, 7.f * sc, ImGui::IsItemHovered() ? text(1.f) : muted(1.f));
    if (pill("pill", {fa.x + fh + 8.f * sc, fa.y}, {b.x - pad, fa.y + fh}, m)) m->setEnabled(!m->enabled());
    ImGui::PopID();
}

void searchBox(ImVec2 a, float width) {
    float sc = s(), h = 34.f * sc;
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(a);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {14.f * sc, (h - body * sc) * 0.5f});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, h * 0.5f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, vec4(chip));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, vec4(chipHover));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, vec4(chipHover));
    ImGui::PushStyleColor(ImGuiCol_Border, vec4(hairline));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, vec4(dim));
    ImGui::PushFont(fontRegular, body * sc);
    ImGui::SetNextItemWidth(width);
    ImGui::InputTextWithHint("##search", i18n::tr("Search modules …"), search, sizeof(search));
    ImGui::PopFont();
    ImGui::PopStyleColor(5);
    ImGui::PopStyleVar(3);
    (void)d;
}

void modulePanel(Module* m) {
    paragraph(i18n::tr(m->about().c_str()), text(0.72f), body * s());
    if (!m->warning().empty()) {
        ImGui::Spacing();
        warning(m->warning().c_str());
    }
    if (!m->available()) {
        ImGui::Spacing();
        paragraph(i18n::tr("A signature is missing on this Minecraft version, so the module is off. A Facet update brings it back."),
                  bad(1.f), note * s());
        return;
    }
    divider();
    m->drawSettings();
}

}

ImVec2 buttonSize(const char* label) {
    float sc = s();
    ImVec2 t = measure(fontRegular, note * sc, label);
    return {std::round(t.x + 28.f * sc), std::round(t.y + 14.f * sc)};
}

namespace {

ImVec2 chipSize(const char* label) {
    float sc = s();
    ImVec2 t = measure(fontRegular, note * sc, label);
    return {std::round(t.x + 28.f * sc), std::round(t.y + 12.f * sc)};
}

}

void rowLabel(const char* label, float height) {
    float size = body * s();
    ImVec2 p = ImGui::GetCursorScreenPos();
    textAt(ImGui::GetWindowDrawList(), fontRegular, size, snap({p.x, p.y + (height - size) * 0.5f}), text(0.92f), i18n::tr(label));
}

namespace {

bool rawButton(const char* id, const char* shown) {
    float sc = s();
    ImVec2 box = buttonSize(shown);
    ImVec2 p = snap(ImGui::GetCursorScreenPos());
    bool pressed = ImGui::InvisibleButton(id, box);
    bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float r = 8.f * sc;
    d->AddRectFilled(p, p + box, rgba(held ? chipHeld : hovered ? chipHover : chip, 1.f), r);
    d->AddRect(p, p + box, rgba(hovered ? edge : hairline, 1.f), r, 0, 1.f);
    textAt(d, fontRegular, note * sc, snap({p.x + 14.f * sc, p.y + 7.f * sc}), text(hovered ? 1.f : 0.9f), shown);
    return pressed;
}

bool buttonRow(const char* label, const char* action) {
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 box = buttonSize(i18n::tr(action));
    rowLabel(label, box.y);
    ImGui::SetCursorScreenPos({p.x + width - box.x, p.y});
    return button(action);
}

bool rawButtonRow(const char* id, const char* label, const char* shown) {
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 box = buttonSize(shown);
    rowLabel(label, box.y);
    ImGui::SetCursorScreenPos({p.x + width - box.x, p.y});
    return rawButton(id, shown);
}

// each language keeps its own name, so these two have no German entry
void languageRow() {
    static constexpr const char* names[] = {"English", "Deutsch"};
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 en = chipSize(names[0]), de = chipSize(names[1]);
    rowLabel("Language", en.y);
    ImGui::SetCursorScreenPos({p.x + width - en.x - de.x - std::round(6.f * s()), p.y});
    int picked = i18n::german() ? 1 : 0;
    if (chips("language", names, picked)) i18n::setGerman(picked == 1);
}

void infoPage() {
    float sc = s();
    applyPickedKey();
    paragraph(i18n::tr("Facet runs next to OderSo, takes none of its keys and only reads the game itself."), text(0.72f), body * sc);
    divider();

    auto st = sigs::stats();
    stat("Minecraft", st.game.empty() ? i18n::tr("unknown") : st.game);
    bool older = !st.matched.empty() && st.matched != st.game;
    std::string found = older ? i18n::fmt("{} of {} found (from {})", st.found, st.total, st.matched)
                              : i18n::fmt("{} of {} found", st.found, st.total);
    stat("Signatures", found, st.total && st.found == st.total ? good(1.f) : amber(1.f));
    stat("Input", i18n::tr(gameinput::active() ? "GameInput, blocked in the menu" : "Window messages"));
    stat("Overlay", i18n::fmt("{:.2f} ms per frame", dx::overlayMs()));
    divider();

    languageRow();
    ImGui::Spacing();
    bool waiting = input::capturingKey();
    std::string key = waiting ? i18n::tr("Press a key …") : keyName(input::menuKey());
    if (rawButtonRow("##menuKey", "Menu key", key.c_str()) && !waiting) {
        keyMessage = nullptr;
        input::captureKey(onKey);
    }
    if (keyMessage) warning(keyMessage);
    ImGui::Spacing();
    if (buttonRow("Ctrl+End works in game too", "Unload Facet")) client::requestUnload();
}

void panelHeader(ImDrawList* d, ImVec2 a, float width, Module* m) {
    float sc = s();
    float box = 40.f * sc;
    d->AddRectFilled(a, a + ImVec2{box, box}, rgba(iconBox, 1.f), 9.f * sc);
    if (m) {
        float px = std::max(1.f, std::round(26.f * sc / 16.f)) * 16.f;
        icons::draw(d, m->icon(), snap({a.x + (box - px) * 0.5f, a.y + (box - px) * 0.5f}), px, m->available() ? 1.f : 0.45f);
    } else {
        gearIcon(d, {a.x + box * 0.5f, a.y + box * 0.5f}, 10.f * sc, text(1.f));
    }
    std::string title = m ? m->title() : i18n::tr("Info & Key");
    std::string sub = m ? i18n::tr(m->category().c_str()) : std::string("facet " FACET_VERSION);
    float tx = a.x + box + 12.f * sc;
    textAt(d, fontBold, 20.f * sc, snap({tx, a.y - 1.f * sc}), text(1.f), title);
    textAt(d, fontMono, 11.5f * sc, snap({tx, a.y + 24.f * sc}), rgba(dim, 1.f), sub);
    ImVec2 c{a.x + width - 8.f * sc, a.y + 10.f * sc};
    ImGui::SetCursorScreenPos({c.x - 12.f * sc, c.y - 12.f * sc});
    if (ImGui::InvisibleButton("close", {24.f * sc, 24.f * sc})) selected = noPanel;
    cross(d, c, 5.f * sc, ImGui::IsItemHovered() ? text(1.f) : muted(1.f));
}

void sidePanel(ImVec2 a, ImVec2 b) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    auto& list = modules::all();
    Module* m = selected >= 0 ? list[size_t(selected)] : nullptr;
    d->AddRectFilled(a, b, raised(1.f), 12.f * sc);
    d->AddRect(a, b, line(1.f), 12.f * sc, 0, 1.f);
    float pad = 18.f * sc;
    ImGui::PushID("panel");
    panelHeader(d, snap({a.x + pad, a.y + pad}), b.x - a.x - pad * 2.f, m);
    float y = a.y + pad + 40.f * sc + 14.f * sc;
    if (m) {
        if (pill("panelPill", snap({a.x + pad, y}), snap({b.x - pad, y + 34.f * sc}), m)) m->setEnabled(!m->enabled());
        y += 34.f * sc + 12.f * sc;
    }
    ImVec2 c0 = snap({a.x + pad, y}), c1 = snap({b.x - pad + 8.f * sc, b.y - 2.f * sc});
    ImGui::SetCursorScreenPos(c0);
    static int shownPanel = noPanel;
    if (std::exchange(shownPanel, selected) != selected) ImGui::SetNextWindowScroll({0.f, 0.f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.f, 0.f});
    if (ImGui::BeginChild("settings", c1 - c0, 0, ImGuiWindowFlags_NoBackground)) {
        if (m) modulePanel(m);
        else infoPage();
        ImGui::Dummy({0.f, 8.f * sc});
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopID();
}

void moduleGrid(ImVec2 a, ImVec2 b) {
    float sc = s();
    auto& list = modules::all();
    ImGui::SetCursorScreenPos(a);
    static int shownFilter = -1;
    if (std::exchange(shownFilter, category) != category) ImGui::SetNextWindowScroll({0.f, 0.f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.f, 0.f});
    if (ImGui::BeginChild("grid", b - a, 0, ImGuiWindowFlags_NoBackground)) {
        ImDrawList* d = ImGui::GetWindowDrawList();
        ImVec2 o = ImGui::GetCursorScreenPos();
        float width = b.x - a.x - 8.f * sc, gap = 10.f * sc;
        int cols = selected == noPanel ? 3 : 2;
        float cw = std::floor((width - gap * float(cols - 1)) / float(cols)), ch = std::round(116.f * sc);
        float y = o.y;
        bool any = false;
        for (int c = 1; c < 4; c++) {
            if (category > 0 && category != c) continue;
            std::vector<int> shown;
            for (int i = 0; i < int(list.size()); i++)
                if (list[size_t(i)]->category() == categories[c] && matches(list[size_t(i)])) shown.push_back(i);
            if (shown.empty()) continue;
            any = true;
            textAt(d, fontBold, note * sc, snap({o.x, y}), text(1.f), i18n::tr(categories[c]));
            y += 24.f * sc;
            for (int k = 0; k < int(shown.size()); k++) {
                float x = o.x + float(k % cols) * (cw + gap);
                float top = y + float(k / cols) * (ch + gap);
                card(list[size_t(shown[size_t(k)])], shown[size_t(k)], snap({x, top}), snap({x + cw, top + ch}));
            }
            y += float((int(shown.size()) + cols - 1) / cols) * (ch + gap) + 8.f * sc;
        }
        if (!any) textAt(d, fontRegular, body * sc, snap({o.x, y + 8.f * sc}), muted(1.f), i18n::tr("No module matches your search."));
        ImGui::SetCursorScreenPos({o.x, o.y});
        ImGui::Dummy({1.f, y - o.y});
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void topBar(ImVec2 a, ImVec2 b) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float mid = std::round((a.y + b.y) * 0.5f);
    searchBox({a.x, mid - 17.f * sc}, std::round(250.f * sc));

    ImVec2 c{b.x - 15.f * sc, mid};
    ImGui::SetCursorScreenPos({c.x - 15.f * sc, c.y - 15.f * sc});
    if (ImGui::InvisibleButton("close", {30.f * sc, 30.f * sc})) ui::toggleMenu(false);
    bool hot = ImGui::IsItemHovered();
    d->AddCircle(c, 15.f * sc, rgba(hot ? edge : hairline, 1.f), 0, 1.f);
    cross(d, c, 4.5f * sc, hot ? text(1.f) : muted(1.f));

    auto& list = modules::all();
    int on = 0;
    for (auto* m : list) on += m->enabled() && m->available();
    std::string count = i18n::fmt("{} of {} on", on, list.size());
    float size = 12.f * sc;
    ImVec2 t = measure(fontMono, size, count);
    ImVec2 at = snap({c.x - 15.f * sc - 14.f * sc - t.x, mid - t.y * 0.5f});
    textAt(d, fontMono, size, at, muted(1.f), count);
    d->AddCircleFilled({at.x - 10.f * sc, mid}, 3.5f * sc, on ? good(1.f) : rgba(dim, 1.f));
}

}

void preloadHero() {
    auto image = decodeHeroResource();
    std::scoped_lock g(heroLock);
    decodedHero = std::move(image);
    heroDecoded = true;
}

void load(float scale) {
    auto& io = ImGui::GetIO();
    if (!fontRegular) {
        // load embedded fonts first so we never waste startup I/O parsing Segoe UI from disk unless needed
        fontBrand = embeddedFont(2);
        fontBrandBold = embeddedFont(3);
        fontMono = embeddedFont(4);
        fontRegular = fontBrand ? fontBrand : loadFont({L"segoeui.ttf", L"arial.ttf"});
        fontBold = fontBrandBold ? fontBrandBold : loadFont({L"seguisb.ttf", L"segoeuib.ttf", L"arialbd.ttf"});
        if (!fontRegular) fontRegular = io.Fonts->AddFontDefaultVector();
        if (!fontBold) fontBold = fontRegular;
        if (!fontMono) fontMono = fontRegular;
        io.FontDefault = fontRegular;
    }
    ImGuiStyle style;
    style.WindowPadding = {10.f, 8.f};
    style.WindowBorderSize = 0.f;
    style.ChildBorderSize = 0.f;
    style.PopupBorderSize = 1.f;
    style.PopupRounding = 8.f;
    style.ItemSpacing = {8.f, 8.f};
    style.ScrollbarSize = 6.f;
    style.ScrollbarRounding = 3.f;
    style.AntiAliasedFill = true;
    style.AntiAliasedLines = true;
    style.Colors[ImGuiCol_WindowBg] = {0, 0, 0, 0};
    style.Colors[ImGuiCol_ChildBg] = {0, 0, 0, 0};
    style.Colors[ImGuiCol_PopupBg] = vec4(chip);
    style.Colors[ImGuiCol_Border] = vec4(hairline);
    style.Colors[ImGuiCol_ScrollbarBg] = {0, 0, 0, 0};
    style.Colors[ImGuiCol_ScrollbarGrab] = vec4(track);
    style.Colors[ImGuiCol_ScrollbarGrabHovered] = vec4(edge);
    style.Colors[ImGuiCol_ScrollbarGrabActive] = vec4(dim);
    style.Colors[ImGuiCol_Text] = vec4(ink);
    style.Colors[ImGuiCol_TextDisabled] = vec4(grey);
    style.ScaleAllSizes(scale);
    ImGui::GetStyle() = style;
}

ImFont* regular() { return fontRegular; }
ImFont* bold() { return fontBold; }

ImU32 rgba(unsigned hex, float alpha) {
    float a = std::clamp(alpha, 0.f, 1.f) * ImGui::GetStyle().Alpha;
    return IM_COL32((hex >> 16) & 0xFF, (hex >> 8) & 0xFF, hex & 0xFF, int(a * 255.f + 0.5f));
}

ImU32 accent(float a) { return rgba(0xF28DB2, a); }
ImU32 accent2(float a) { return rgba(0xF7B3CC, a); }
ImU32 panel(float a) { return rgba(base, a); }
ImU32 raised(float a) { return rgba(chip, a); }
ImU32 line(float a) { return rgba(hairline, a); }
ImU32 text(float a) { return rgba(ink, a); }
ImU32 muted(float a) { return rgba(grey, a); }
ImU32 amber(float a) { return rgba(0xE3B474, a); }
ImU32 good(float a) { return rgba(0x7CD3A8, a); }
ImU32 bad(float a) { return rgba(0xE07A84, a); }

bool toggle(const char* id, bool on, bool usable) {
    float sc = s();
    ImVec2 size{36.f * sc, 20.f * sc};
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(id, size) && usable;
    bool hovered = usable && ImGui::IsItemHovered();
    float* t = ImGui::GetStateStorage()->GetFloatRef(ImGui::GetItemID(), on ? 1.f : 0.f);
    float step = ImGui::GetIO().DeltaTime / 0.14f;
    *t = on ? std::min(1.f, *t + step) : std::max(0.f, *t - step);
    float k = *t * *t * (3.f - 2.f * *t);
    float a = usable ? 1.f : 0.45f;
    ImU32 bar = mix(rgba(hovered ? trackHover : track, a), hovered ? accent2(a) : accent(a), k);
    ImU32 knob = mix(rgba(hovered ? dimHover : dim, a), panel(a), k);
    float r = size.y * 0.5f;
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, p + size, bar, r);
    d->AddCircleFilled({p.x + r + (size.x - r * 2.f) * k, p.y + r}, r - 3.f * sc, knob);
    return clicked;
}

bool toggleRow(const char* label, bool on, bool usable) {
    float sc = s();
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddText(fontRegular, 14.f * sc, {p.x, p.y + 2.f * sc}, text(usable ? 0.9f : 0.45f), i18n::tr(label));
    ImGui::SetCursorScreenPos({p.x + width - 38.f * sc, p.y});
    bool clicked = toggle(label, on, usable);
    ImGui::Dummy({0.f, 4.f * sc});
    return clicked;
}

bool chips(const char* id, std::span<const char* const> labels, int& picked) {
    float sc = s(), size = note * sc, gap = std::round(6.f * sc);
    float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    ImDrawList* d = ImGui::GetWindowDrawList();
    bool changed = false;
    ImGui::PushID(id);
    for (int i = 0; i < int(labels.size()); i++) {
        const char* label = i18n::tr(labels[size_t(i)]);
        ImVec2 ts = measure(fontRegular, size, label), box = chipSize(label);
        // a chip that would run past the edge starts the next line
        if (i && ImGui::GetItemRectMax().x + gap + box.x <= right) ImGui::SameLine(0.f, gap);
        ImVec2 p = snap(ImGui::GetCursorScreenPos()), q = p + box;
        ImGui::PushID(i);
        bool pressed = ImGui::InvisibleButton("chip", box);
        bool hover = ImGui::IsItemHovered();
        ImGui::PopID();
        bool on = picked == i;
        float r = std::floor(box.y * 0.5f);
        ImVec2 at{std::round(p.x + (box.x - ts.x) * 0.5f), std::round(p.y + (box.y - ts.y) * 0.5f)};
        if (on) {
            d->AddRectFilled(p, q, accent(1.f), r);
            textAt(d, fontRegular, size, at, panel(1.f), label);
        } else {
            d->AddRectFilled(p, q, raised(1.f), r);
            d->AddRect(p, q, hover ? muted(0.25f) : line(1.f), r, 0, 1.f);
            textAt(d, fontRegular, size, at, hover ? text(1.f) : muted(1.f), label);
        }
        if (pressed && !on) {
            picked = i;
            changed = true;
        }
    }
    ImGui::PopID();
    return changed;
}

bool swatches(const char* id, std::span<const Swatch> colors, int& picked, bool lit) {
    // the ring around the picked swatch reaches past the row, so the row keeps that much room on every side
    float sc = s(), r = 8.f * sc, step = r * 2.f + 7.f * sc, ring = std::ceil(4.f * sc);
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImVec2 row = ImGui::GetCursorScreenPos();
    bool changed = false;
    ImGui::PushID(id);
    for (int i = 0; i < int(colors.size()); i++) {
        ImVec2 c{row.x + ring + r + float(i) * step, row.y + ring + r};
        ImGui::SetCursorScreenPos({c.x - r, c.y - r});
        ImGui::PushID(i);
        bool pressed = ImGui::InvisibleButton("swatch", {r * 2.f, r * 2.f});
        bool hover = ImGui::IsItemHovered();
        ImGui::PopID();
        bool on = picked == i;
        d->AddCircleFilled(c, r - (on ? 0.f : 1.5f * sc), rgba(colors[size_t(i)].rgb, lit ? 1.f : 0.45f));
        if (on) d->AddCircle(c, r + 3.f * sc, text(0.95f), 0, 2.f * sc);
        else if (hover) d->AddCircle(c, r + 2.f * sc, text(0.4f), 0, 1.5f * sc);
        if (hover) ImGui::SetTooltip("%s", i18n::tr(colors[size_t(i)].name));
        if (pressed && !on) {
            picked = i;
            changed = true;
        }
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(row);
    ImGui::Dummy({float(colors.size()) * step - 7.f * sc + ring * 2.f, r * 2.f + ring * 2.f});
    return changed;
}

bool slider(const char* label, int* value, int min, int max, const char* format) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    float size = body * sc;
    char shown[32];
    std::snprintf(shown, sizeof(shown), format, *value);
    ImVec2 vt = measure(fontRegular, size, shown);
    textAt(d, fontRegular, size, p, text(0.92f), i18n::tr(label));
    textAt(d, fontRegular, size, {p.x + width - vt.x, p.y}, muted(1.f), shown);
    ImGui::Dummy({width, size});

    ImVec2 a = ImGui::GetCursorScreenPos();
    float h = 16.f * sc;
    ImGui::InvisibleButton(label, {width, h});
    bool changed = false;
    float knobR = 7.f * sc;
    float left = a.x + knobR, right = a.x + width - knobR;
    if (ImGui::IsItemActive() && right > left) {
        float t = std::clamp((ImGui::GetIO().MousePos.x - left) / (right - left), 0.f, 1.f);
        int step = max - min > 400 ? 10 : 1;
        int v = min + int(std::round(t * float(max - min) / float(step))) * step;
        v = std::clamp(v, min, max);
        if (v != *value) {
            *value = v;
            changed = true;
        }
    }
    float t = float(*value - min) / float(std::max(1, max - min));
    float cy = std::round(a.y + h * 0.5f), th = 2.f * sc;
    float x = left + (right - left) * t;
    d->AddRectFilled({a.x, cy - th}, {a.x + width, cy + th}, rgba(track, 1.f), th);
    d->AddRectFilled({a.x, cy - th}, {x, cy + th}, accent(1.f), th);
    bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
    d->AddCircleFilled({x, cy}, knobR + (hot ? 1.f * sc : 0.f), text(1.f));
    ImGui::Dummy({0.f, 4.f * sc});
    return changed;
}

bool sliderf(const char* label, float* value, float min, float max, float step, float reset, const char* format) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    float size = body * sc;
    char shown[32];
    std::snprintf(shown, sizeof(shown), format, *value);
    ImVec2 vt = measure(fontRegular, size, shown);
    textAt(d, fontRegular, size, p, text(0.92f), i18n::tr(label));
    textAt(d, fontRegular, size, {p.x + width - vt.x, p.y}, muted(1.f), shown);
    ImGui::Dummy({width, size});

    ImVec2 a = ImGui::GetCursorScreenPos();
    float h = 16.f * sc;
    ImGui::InvisibleButton(label, {width, h});
    float knobR = 7.f * sc;
    float left = a.x + knobR, right = a.x + width - knobR;
    float before = *value;
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
        *value = reset;
        ImGui::ClearActiveID();
    } else if (ImGui::IsItemActive()) {
        if (right > left) {
            float t = std::clamp((ImGui::GetIO().MousePos.x - left) / (right - left), 0.f, 1.f);
            *value = std::clamp(min + std::round(t * (max - min) / step) * step, min, max);
        }
        fadeAsked = true;
    }
    float t = (*value - min) / std::max(step, max - min);
    float cy = std::round(a.y + h * 0.5f), th = 2.f * sc;
    float x = left + (right - left) * t;
    d->AddRectFilled({a.x, cy - th}, {a.x + width, cy + th}, rgba(track, 1.f), th);
    float from = min < 0.f && max > 0.f ? left + (right - left) * (-min / (max - min)) : a.x;
    d->AddRectFilled({std::min(from, x), cy - th}, {std::max(from, x), cy + th}, accent(1.f), th);
    bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
    d->AddCircleFilled({x, cy}, knobR + (hot ? 1.f * sc : 0.f), text(1.f));
    ImGui::Dummy({0.f, 4.f * sc});
    return *value != before;
}

bool button(const char* label) {
    float sc = s();
    const char* shown = i18n::tr(label);
    ImVec2 box = buttonSize(shown);
    ImVec2 p = snap(ImGui::GetCursorScreenPos());
    bool pressed = ImGui::InvisibleButton(label, box);
    bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float r = 8.f * sc;
    d->AddRectFilled(p, p + box, rgba(held ? chipHeld : hovered ? chipHover : chip, 1.f), r);
    d->AddRect(p, p + box, rgba(hovered ? edge : hairline, 1.f), r, 0, 1.f);
    textAt(d, fontRegular, note * sc, snap({p.x + 14.f * sc, p.y + 7.f * sc}), text(hovered ? 1.f : 0.9f), shown);
    return pressed;
}

void hint(const char* t) { paragraph(i18n::tr(t), muted(1.f), note * s()); }

void warning(const char* t) {
    float sc = s();
    float size = note * sc, r = 3.f * sc, indent = r * 2.f + 8.f * sc;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddCircleFilled({p.x + r, p.y + std::round(size * leading) * 0.5f + 1.f * sc}, r, amber(1.f));
    ImGui::Indent(indent);
    paragraph(i18n::tr(t), amber(1.f), size);
    ImGui::Unindent(indent);
}

void stat(const char* label, const std::string& value, ImU32 color) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    float size = body * sc;
    ImVec2 vt = measure(fontRegular, size, value);
    textAt(d, fontRegular, size, p, muted(1.f), i18n::tr(label));
    textAt(d, fontRegular, size, {p.x + width - vt.x, p.y}, color ? color : text(1.f), value);
    ImGui::Dummy({width, size + 4.f * sc});
}

void heading(const char* t) { paragraph(i18n::tr(t), text(1.f), strong * s(), fontBold); }

void notice(const char* message) {
    float sc = s(), size = note * sc;
    ImDrawList* d = ImGui::GetForegroundDrawList();
    ImVec2 t = measure(fontRegular, size, message);
    ImVec2 pad{16.f * sc, 9.f * sc};
    float dot = 3.f * sc, lead = dot * 2.f + 8.f * sc;
    float w = t.x + lead + pad.x * 2.f;
    ImVec2 a = snap({(ImGui::GetIO().DisplaySize.x - w) * 0.5f, 24.f * sc}), b = snap({a.x + w, a.y + t.y + pad.y * 2.f});
    d->AddRectFilled(a, b, panel(0.94f), 999.f);
    d->AddRect(a, b, line(1.f), 999.f, 0, 1.f);
    d->AddCircleFilled({a.x + pad.x + dot, std::round((a.y + b.y) * 0.5f)}, dot, accent(1.f));
    textAt(d, fontRegular, size, {a.x + pad.x + lead, a.y + pad.y}, text(1.f), message);
}

// item textures are 16 pixels; ImGui's linear filter would smear them when drawn larger
void pixelImage(ImDrawList* d, ImTextureID texture, ImVec2 a, ImVec2 b, float alpha) {
    auto& io = ImGui::GetPlatformIO();
    if (io.DrawCallback_SetSamplerNearest) d->AddCallback(io.DrawCallback_SetSamplerNearest, nullptr);
    d->AddImage(texture, a, b, {0, 0}, {1, 1}, rgba(0xFFFFFF, alpha));
    if (io.DrawCallback_SetSamplerLinear) d->AddCallback(io.DrawCallback_SetSamplerLinear, nullptr);
}

void welcome(float alpha, float left) {
    if (alpha <= 0.f) return;
    float sc = s();
    ImDrawList* d = ImGui::GetForegroundDrawList();
    ImFont* face = fontBrand ? fontBrand : fontRegular;
    ImFont* faceBold = fontBrandBold ? fontBrandBold : fontBold;
    std::string title = i18n::tr("Loaded and ready"), key = keyName(input::menuKey()), rest = i18n::tr("opens the menu");
    float wordH = 24.f * sc, titleSize = 16.5f * sc, keySize = 13.f * sc, restSize = 14.f * sc;
    ImVec2 tt = measure(faceBold, titleSize, title);
    ImVec2 kt = measure(faceBold, keySize, key), rt = measure(face, restSize, rest);
    float wordW = logo::width(wordH);
    ImVec2 keyPad{7.f * sc, 3.f * sc};
    float chipW = kt.x + keyPad.x * 2.f, chipH = kt.y + keyPad.y * 2.f;
    float padX = 24.f * sc, padY = 16.f * sc, gap = 20.f * sc, rowGap = 7.f * sc;
    float textW = std::max(tt.x, chipW + 8.f * sc + rt.x);
    float w = padX + wordW + gap * 2.f + 1.f + textW + padX;
    float h = std::max(wordH + padY * 2.f, padY * 2.f + tt.y + rowGap + chipH);
    float rounding = 12.f * sc;
    ImVec2 a = snap({(ImGui::GetIO().DisplaySize.x - w) * 0.5f, 26.f * sc - (1.f - alpha) * 12.f * sc}), b = snap({a.x + w, a.y + h});

    for (int i = 1; i <= 4; i++) {
        float g = float(i) * 2.5f * sc;
        d->AddRectFilled({a.x - g, a.y - g * 0.5f}, {b.x + g, b.y + g * 1.5f}, rgba(0x000000, 0.05f * alpha), rounding + g);
    }
    d->AddRectFilled(a, b, rgba(base, 0.97f * alpha), rounding);
    d->AddRect(a, b, rgba(hairline, alpha), rounding, 0, 1.f);

    ImVec2 wp = snap({a.x + padX, (a.y + b.y - wordH) * 0.5f});
    logo::draw(d, wp, wordH, alpha, true);

    float sx = a.x + padX + wordW + gap;
    vline(d, sx, a.y + padY + 3.f * sc, b.y - padY - 3.f * sc, rgba(hairline, alpha));

    float x = sx + 1.f + gap, y = std::round((a.y + b.y - (tt.y + rowGap + chipH)) * 0.5f);
    textAt(d, faceBold, titleSize, {x, y}, text(alpha), title);
    ImVec2 ka = snap({x, y + tt.y + rowGap}), kb{ka.x + chipW, ka.y + chipH};
    d->AddRectFilled(ka, kb, rgba(chip, alpha), 6.f * sc);
    d->AddRect(ka, kb, rgba(edge, alpha), 6.f * sc, 0, 1.f);
    textAt(d, faceBold, keySize, {ka.x + keyPad.x, ka.y + keyPad.y}, text(alpha), key);
    textAt(d, face, restSize, snap({kb.x + 8.f * sc, (ka.y + kb.y - rt.y) * 0.5f}), muted(alpha), rest);

    // the pink line along the bottom runs out with the time the card stays up
    float x0 = a.x + rounding, x1 = b.x - rounding;
    if (left > 0.f) d->AddRectFilled({x0, b.y - 3.f * sc}, {x0 + (x1 - x0) * left, b.y - 1.f * sc}, accent(alpha), 1.f * sc);
}

void menu(float openAlpha) {
    float sc = s();
    auto& io = ImGui::GetIO();
    fade = fadeAsked ? std::max(0.18f, fade - io.DeltaTime / 0.15f) : std::min(1.f, fade + io.DeltaTime / 0.15f);
    fadeAsked = false;
    float alpha = openAlpha * fade;
    auto& list = modules::all();
    if (selected >= int(list.size())) selected = noPanel;
    static int prevSelected = noPanel;
    if (prevSelected == infoPanel && selected != infoPanel) {
        input::captureKey(nullptr);
        pickedKey.store(-1);
        keyMessage = nullptr;
    }
    prevSelected = selected;
    float maxW = std::max(320.f, io.DisplaySize.x - 24.f * sc);
    float maxH = std::max(240.f, io.DisplaySize.y - 24.f * sc);
    ImVec2 size{std::min(std::round(1180.f * sc), maxW), std::min(std::round(640.f * sc), maxH)};
    // position slide uses openAlpha only so fading the menu during slider drags never shifts the window
    ImVec2 pos = snap({(io.DisplaySize.x - size.x) * 0.5f, (io.DisplaySize.y - size.y) * 0.5f + (1.f - openAlpha) * 16.f * sc});
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.f, 0.f});
    ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoFocusOnAppearing;
    bool shown = ImGui::Begin("##facet", nullptr, flags);
    ImGui::PopStyleVar();
    if (shown) {
        ImDrawList* d = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetWindowPos(), q = p + size;
        float fit = std::min(1.f, size.x / std::max(1.f, 1180.f * sc));
        float rounding = 12.f * sc, sideW = std::round(212.f * sc * fit);
        d->AddRectFilled(p, q, panel(1.f), rounding);
        sidebar(p, {p.x + sideW, q.y}, rounding);
        d->AddRect(p, q, line(1.f), rounding, 0, 1.f);

        float left = p.x + sideW + 22.f * sc, right = q.x - 20.f * sc, top = p.y + std::round(64.f * sc);
        topBar({left, p.y}, {right, top});
        float gridRight = right;
        if (selected != noPanel) {
            float panelW = std::round(440.f * sc * fit);
            gridRight = right - panelW - 16.f * sc;
            sidePanel(snap({right - panelW, top}), snap({right, q.y - 20.f * sc}));
        }
        moduleGrid(snap({left, top}), snap({gridRight + 8.f * sc, q.y - 2.f * sc}));
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void unload() {
    heroTried = false;
    if (!hero) return;
    ImGui::UnregisterUserTexture(hero);
    IM_DELETE(hero);
    hero = nullptr;
}

}

static const i18n::Entry german[] = {
    {"MODULES", "MODULE"},
    {"All modules", "Alle Module"},
    {"Crystal", "Crystal"},
    {"Totem", "Totem"},
    {"Visual", "Optik"},
    {"menu", "Menü"},
    {"Enabled", "An"},
    {"Disabled", "Aus"},
    {"Not available on this Minecraft version.", "Auf dieser Minecraft-Version nicht verfügbar."},
    {"Search modules …", "Module suchen …"},
    {"No module matches your search.", "Kein Modul passt zu deiner Suche."},
    {"{} of {} on", "{} von {} an"},
    {"Loaded and ready", "Geladen und bereit"},
    {"opens the menu", "öffnet das Menü"},
    {"Right Shift", "Rechts-Shift"},
    {"Left Shift", "Links-Shift"},
    {"Right Ctrl", "Rechts-Strg"},
    {"Left Ctrl", "Links-Strg"},
    {"Right Alt", "Alt Gr"},
    {"Insert", "Einfg"},
    {"Delete", "Entf"},
    {"Home", "Pos1"},
    {"End", "Ende"},
    {"Page Up", "Bild auf"},
    {"Page Down", "Bild ab"},
    {"Backspace", "Rücktaste"},
    {"Caps Lock", "Feststell"},
    {"Up Arrow", "Pfeil hoch"},
    {"Down Arrow", "Pfeil runter"},
    {"Left Arrow", "Pfeil links"},
    {"Right Arrow", "Pfeil rechts"},
    {"Key {}", "Taste {}"},
    {"OderSo already uses this key.", "Diese Taste nutzt schon OderSo."},
    {"You need this key in the game.", "Diese Taste brauchst du im Spiel."},
    {"Ctrl+End unloads Facet, so End can't open the menu.", "Strg+Ende entlädt Facet, deshalb kann Ende nicht das Menü öffnen."},
    {"Not available", "Nicht verfügbar"},
    {"Info & Key", "Info & Taste"},
    {"A signature is missing on this Minecraft version, so the module is off. A Facet update brings it back.",
     "Auf dieser Minecraft-Version fehlt eine Signatur, deshalb ist das Modul aus. Ein Update von Facet bringt es zurück."},
    {"Facet runs next to OderSo, takes none of its keys and only reads the game itself.",
     "Facet läuft neben OderSo, nimmt keine von dessen Tasten und liest nur das Spiel selbst."},
    {"unknown", "unbekannt"},
    {"{} of {} found", "{} von {} gefunden"},
    {"{} of {} found (from {})", "{} von {} gefunden (Stand {})"},
    {"Signatures", "Signaturen"},
    {"signatures", "Signaturen"},
    {"Input", "Eingabe"},
    {"GameInput, blocked in the menu", "GameInput, im Menü gesperrt"},
    {"Window messages", "Fenster-Nachrichten"},
    {"{:.2f} ms per frame", "{:.2f} ms pro Bild"},
    {"Language", "Sprache"},
    {"Press a key …", "Taste drücken …"},
    {"Menu key", "Menü-Taste"},
    {"Ctrl+End works in game too", "Strg+Ende geht auch im Spiel"},
    {"Unload Facet", "Facet entladen"},
};
static const i18n::Table table(german);
