#include "Theme.hpp"
#include "Ui.hpp"
#include "core/Client.hpp"
#include "core/Config.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Options.hpp"
#include "hook/Dx.hpp"
#include "hook/Frames.hpp"
#include "hook/GameInput.hpp"
#include "hook/Input.hpp"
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
// Instrument Serif Italic, only for the large titles
ImFont* fontSerif = nullptr;

// one dark ground with a darker rail; everything else is lines, type and one pink
constexpr unsigned base = 0x141215, rail = 0x0F0E11, hover = 0x1A181C, rowHover = 0x19171C, rowPicked = 0x1E1B21;
constexpr unsigned chip = 0x1F1C21, chipHover = 0x26232A, chipHeld = 0x2C2930;
constexpr unsigned hairline = 0x2A272D, edge = 0x3A363D, track = 0x2C292F, trackHover = 0x37343A;
constexpr unsigned ink = 0xEDEAEE, grey = 0x9C969F, dim = 0x726C76, dimHover = 0x8E8891, soft = 0xCFC9D2, field = 0x18161B;
constexpr unsigned pink = 0xF28DB2, pinkLight = 0xF7B3CC;
// the window sits a shade deeper than the page card, which is lifted by a soft gradient, a shadow and light rims
constexpr unsigned winBg = 0x121015, winEdge = 0x2F2B34, railBg = 0x0D0B10, railEdge = 0x26222B, railRule = 0x221E27;
constexpr unsigned pageTop = 0x18151C, pageBottom = 0x151219, pageEdge = 0x312C37, orb = 0x120F16, orbEdge = 0x36303D;
constexpr unsigned pickedTop = 0x211D26, pickedBottom = 0x1C1921, pickedEdge = 0x35303C, rowHoverBg = 0x18151C;
constexpr unsigned railPickedFrom = 0x211A21, railPickedTo = 0x161319, sectionRule = 0x2C2832;
constexpr unsigned stateBg = 0x1C1821, stateEdge = 0x2E2935, stateOnFrom = 0x291F28;
constexpr unsigned searchBg = 0x17141B, searchEdge = 0x2B2731, searchFocus = 0x1B1820, searchFocusEdge = 0x3D3646;
constexpr unsigned valueBg = 0x1E1A24, valueEdge = 0x302B38, statRule = 0x2A2531, tickMark = 0x332F38, kicker = 0x6B6572;
constexpr unsigned knobGround = 0x17141C, knobHalo = 0x141218, white = 0xFFFFFF;

// ImGui sizes a font by ascent plus descent; for Segoe UI that is about 1.33 times the em size
constexpr float tiny = 12.5f, note = 13.5f, body = 15.f, strong = 16.f;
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

void textFit(ImDrawList* d, ImFont* f, float size, ImVec2 p, ImU32 c, std::string_view t, float room) {
    if (t.empty() || room <= 0.f) return;
    if (measure(f, size, t).x <= room) {
        textAt(d, f, size, p, c, t);
        return;
    }
    float dots = measure(f, size, "…").x;
    if (dots > room) return;
    const char* end = t.data() + t.size();
    const char* cut = t.data();
    f->CalcTextSizeA(size, room - dots, 0.f, t.data(), end, &cut);
    while (cut > t.data() && cut[-1] == ' ') --cut;
    std::string_view shown = t.substr(0, size_t(cut - t.data()));
    if (!shown.empty()) textAt(d, f, size, p, c, shown);
    textAt(d, f, size, {p.x + measure(f, size, shown).x, p.y}, c, "…");
}

void hline(ImDrawList* d, float x0, float x1, float y, ImU32 c) { d->AddRectFilled({x0, std::floor(y)}, {x1, std::floor(y) + 1.f}, c); }

unsigned lerpRgb(unsigned a, unsigned b, float t) {
    auto ch = [&](int shift) { return unsigned(std::lround(float((a >> shift) & 0xFF) + (float((b >> shift) & 0xFF) - float((a >> shift) & 0xFF)) * t)) << shift; };
    return ch(16) | ch(8) | ch(0);
}

// a rounded fill whose colour runs from c0 at p0 to c1 at p1; ImGui recolours the shape's own vertices, no texture or shader
void gradientRect(ImDrawList* d, ImVec2 a, ImVec2 b, unsigned c0, unsigned c1, ImVec2 p0, ImVec2 p1,
                  float rounding, ImDrawFlags flags = 0, float alpha = 1.f) {
    int start = d->VtxBuffer.Size;
    d->AddRectFilled(a, b, rgba(c0, alpha), rounding, flags);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(d, start, d->VtxBuffer.Size, p0, p1, rgba(c0, alpha), rgba(c1, alpha));
}

struct Stop {
    float at;
    unsigned rgb;
    float alpha;
};

// a 1 px light rim from x0 to x1 whose colour and strength follow the stops
void rim(ImDrawList* d, float x0, float x1, float y, std::initializer_list<Stop> stops) {
    const Stop* prev = nullptr;
    y = std::floor(y);
    for (const Stop& st : stops) {
        if (prev) {
            ImU32 ca = rgba(prev->rgb, prev->alpha), cb = rgba(st.rgb, st.alpha);
            d->AddRectFilledMultiColor({x0 + (x1 - x0) * prev->at, y}, {x0 + (x1 - x0) * st.at, y + 1.f}, ca, cb, cb, ca);
        }
        prev = &st;
    }
}

// one colour fading along x (or y) by the stops' alphas, drawn only where it overlaps [clipA, clipB]
void fadeRect(ImDrawList* d, ImVec2 a, ImVec2 b, unsigned rgb, std::initializer_list<Stop> stops, bool vertical, ImVec2 clipA, ImVec2 clipB) {
    const Stop* prev = nullptr;
    for (const Stop& st : stops) {
        if (prev) {
            float lo = vertical ? a.y + (b.y - a.y) * prev->at : a.x + (b.x - a.x) * prev->at;
            float hi = vertical ? a.y + (b.y - a.y) * st.at : a.x + (b.x - a.x) * st.at;
            ImVec2 sa = vertical ? ImVec2{a.x, lo} : ImVec2{lo, a.y}, sb = vertical ? ImVec2{b.x, hi} : ImVec2{hi, b.y};
            ImVec2 ca = ImMax(sa, clipA), cb = ImMin(sb, clipB);
            if (ca.x < cb.x && ca.y < cb.y && hi > lo) {
                float t0 = vertical ? (ca.y - lo) / (hi - lo) : (ca.x - lo) / (hi - lo);
                float t1 = vertical ? (cb.y - lo) / (hi - lo) : (cb.x - lo) / (hi - lo);
                ImU32 c0 = rgba(rgb, prev->alpha + (st.alpha - prev->alpha) * t0), c1 = rgba(rgb, prev->alpha + (st.alpha - prev->alpha) * t1);
                if (vertical) d->AddRectFilledMultiColor(ca, cb, c0, c0, c1, c1);
                else d->AddRectFilledMultiColor(ca, cb, c0, c1, c1, c0);
            }
        }
        prev = &st;
    }
}

std::string upper(std::string t) {
    std::ranges::transform(t, t.begin(), [](char c) { return char(c >= 'a' && c <= 'z' ? c - 32 : c); });
    return t;
}

// small upper-case labels with a little air between the letters
float tracked(ImDrawList* d, ImFont* f, float size, ImVec2 p, ImU32 c, std::string_view t, float spacing) {
    float x = p.x;
    const char* at = t.data();
    const char* end = at + t.size();
    while (at < end) {
        const char* next = at + 1;
        while (next < end && (static_cast<unsigned char>(*next) & 0xC0) == 0x80) next++;
        if (d) d->AddText(f, size, {std::floor(x), p.y}, c, at, next);
        x += f->CalcTextSizeA(size, FLT_MAX, 0.f, at, next).x + (next < end ? spacing : 0.f);
        at = next;
    }
    return x - p.x;
}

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

// running text at a fixed spot, outside the layout; returns the height it took
float aboutText(ImDrawList* d, ImVec2 p, float width, std::string_view t, ImU32 c, float size) {
    float lineH = std::round(size * leading), y = p.y;
    const char* at = t.data();
    const char* end = at + t.size();
    while (at < end) {
        const char* cut = fontRegular->CalcWordWrapPosition(size, at, end, width);
        if (d) d->AddText(fontRegular, size, {std::floor(p.x), std::round(y + (lineH - size) * 0.5f)}, c, at, cut);
        y += lineH;
        const char* next = cut;
        while (next < end && *next == ' ') next++;
        if (next < end && *next == '\n') next++;
        if (next == at) break;
        at = next;
    }
    return y - p.y;
}

void divider() {
    ImGui::Spacing();
    ImVec2 c = ImGui::GetCursorScreenPos();
    hline(ImGui::GetWindowDrawList(), c.x, c.x + ImGui::GetContentRegionAvail().x, c.y, line(1.f));
    ImGui::Dummy({0.f, 1.f});
    ImGui::Spacing();
}

// a 0..1 value per item that eases towards `on`, for hover and state fades without a jump
float fadeTo(ImGuiID id, bool on, float seconds = 0.12f) {
    float* t = ImGui::GetStateStorage()->GetFloatRef(id, on ? 1.f : 0.f);
    float step = ImGui::GetIO().DeltaTime / seconds;
    *t = on ? std::min(1.f, *t + step) : std::max(0.f, *t - step);
    return *t * *t * (3.f - 2.f * *t);
}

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
bool fadeAsked = false;
bool fadeHeld = false;
float fade = 1.f;
float openAlpha = 1.f;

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

constexpr const char* categories[] = {"All modules", "Crystal", "Totem", "Visual", "Utility"};
constexpr int categoryCount = int(std::size(categories));
constexpr int infoPanel = -1;
// the menu always shows one page on the right: a module's, or Info & Key
int selected = 0;
int category = 0;
char search[64]{};
// the right page cross-fades when another one is picked
float pageIn = 1.f;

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

// screenshot builds (FACET_SHOTS) draw every module as usable, so pages can be checked outside the game
bool usable(Module* m) {
#ifdef FACET_SHOTS
    (void)m;
    return true;
#else
    return m->available();
#endif
}

// modules are numbered in the order the list shows them: by category, then as registered
int number(int index) {
    auto& list = modules::all();
    if (index < 0 || index >= int(list.size())) return 0;
    int n = 0;
    for (int c = 1; c < categoryCount; c++)
        for (int i = 0; i < int(list.size()); i++) {
            if (list[size_t(i)]->category() != categories[c]) continue;
            n++;
            if (i == index) return n;
        }
    return index + 1;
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

void cross(ImDrawList* d, ImVec2 c, float r, ImU32 col) {
    float w = 1.4f * s();
    d->AddLine({c.x - r, c.y - r}, {c.x + r, c.y + r}, col, w);
    d->AddLine({c.x - r, c.y + r}, {c.x + r, c.y - r}, col, w);
}

std::string lowered(std::string t) {
    std::ranges::transform(t, t.begin(), [](char c) { return char(c >= 'A' && c <= 'Z' ? c + 32 : c); });
    return t;
}

// a text row of the rail: a pink tick and a lighter ground when picked, nothing but the words otherwise
bool railRow(const char* id, ImVec2 a, ImVec2 b, bool active, const std::string& label, const std::string& count) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(a);
    bool clicked = ImGui::InvisibleButton(id, b - a);
    float h = fadeTo(ImGui::GetItemID(), ImGui::IsItemHovered() || active);
    float r = 8.f * sc;
    if (active) {
        gradientRect(d, a, b, railPickedFrom, railPickedTo, a, {b.x, a.y}, r);
        d->AddRect(a, b, rgba(white, 0.04f), r, 0, 1.f);
        hline(d, a.x + r, b.x - r, a.y, rgba(white, 0.05f));
    } else if (h > 0.f) d->AddRectFilled(a, b, rgba(hover, h), r);
    float mid = std::round((a.y + b.y) * 0.5f);
    float on = fadeTo(ImGui::GetID("tick"), active, 0.16f);
    if (on > 0.f) d->AddRectFilled({a.x + 1.f * sc, mid - 8.f * on * sc}, {a.x + 3.f * sc, mid + 8.f * on * sc}, accent(on), 1.f * sc);
    float size = 14.5f * sc;
    ImVec2 labelPos = snap({a.x + 14.f * sc, mid - size * 0.62f});
    float labelRight = b.x - 12.f * sc;
    if (!count.empty()) {
        float cs = 11.f * sc;
        ImVec2 nt = measure(fontMono, cs, count);
        labelRight -= nt.x;
        textAt(d, fontMono, cs, snap({labelRight, mid - nt.y * 0.5f}), active ? accent(0.9f) : rgba(dim, 1.f), count);
        labelRight -= 8.f * sc;
    }
    textFit(d, active ? fontBold : fontRegular, size, labelPos, active ? text(1.f) : rgba(soft, 0.85f + 0.15f * h), label, labelRight - labelPos.x);
    return clicked;
}

void monoPair(ImDrawList* d, ImVec2 p, float width, const std::string& label, const std::string& value, ImU32 valueColor) {
    float sc = s(), size = 11.f * sc;
    float valueLeft = std::min(measure(fontMono, size, label).x + 8.f * sc, width * 0.56f);
    std::string_view shown = value;
    float room = width - valueLeft;
    float valueWidth = std::min(room, measure(fontMono, size, shown).x);
    textFit(d, fontMono, size, {std::floor(p.x + width - valueWidth), p.y}, valueColor, shown, valueWidth);
    textFit(d, fontMono, size, p, rgba(dim, 1.f), label, width - valueWidth - 8.f * sc);
}

void sideRail(ImVec2 p, ImVec2 q, float rounding) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, q, rgba(railBg, 1.f), rounding, ImDrawFlags_RoundCornersLeft);
    vline(d, q.x, p.y + 1.f, q.y - 1.f, rgba(railEdge, 1.f));

    float x0 = p.x + 14.f * sc, x1 = q.x - 14.f * sc;
    float lh = 18.f * sc;
    logo::draw(d, snap({x0 + 12.f * sc, p.y + 30.f * sc}), lh, ImGui::GetStyle().Alpha, false);
    textAt(d, fontMono, 10.5f * sc, snap({x0 + 12.f * sc, p.y + 30.f * sc + lh + 12.f * sc}), rgba(dim, 1.f), "v" FACET_VERSION);

    // a hairline under the brand that starts pink and dies out, then the section label in tracked capitals
    rim(d, x0 + 12.f * sc, x1 - 12.f * sc, p.y + 86.f * sc, {{0.f, pink, 0.34f}, {0.46f, hairline, 0.9f}, {1.f, hairline, 0.f}});
    float y = p.y + 110.f * sc;
    tracked(d, fontMono, 9.5f * sc, snap({x0 + 12.f * sc, y}), rgba(kicker, 1.f), upper(i18n::tr("Modules")), 1.15f * sc);
    y += 22.f * sc;
    auto& list = modules::all();
    for (int i = 0; i < categoryCount; i++) {
        int count = 0;
        for (auto* m : list) count += i == 0 || m->category() == categories[i];
        ImGui::PushID(i);
        if (railRow("category", {x0, y}, {x1, y + 34.f * sc}, category == i, i18n::tr(categories[i]), std::format("{:02}", count))) category = i;
        ImGui::PopID();
        y += 36.f * sc;
    }

    float rowH = 34.f * sc, lineH = std::round(11.f * sc * 1.8f), w = x1 - x0 - 24.f * sc;
    ImVec2 ia{x0, q.y - 14.f * sc - rowH}, ib{x1, q.y - 14.f * sc};
    hline(d, x0 + 12.f * sc, x1 - 12.f * sc, ia.y - 10.f * sc, rgba(railRule, 1.f));
    auto st = sigs::stats();
    int on = 0;
    for (auto* m : list) on += m->enabled() && usable(m);
    bool ok = st.total && st.found == st.total;
    float ly = ia.y - 18.f * sc - lineH * 4.f;
    float lx = x0 + 12.f * sc;
    hline(d, x0, x1, ly - 12.f * sc, rgba(railRule, 1.f));
    monoPair(d, snap({lx, ly}), w, "minecraft", st.game.empty() ? "?" : st.game, rgba(soft, 1.f));
    monoPair(d, snap({lx, ly + lineH}), w, lowered(i18n::tr("Signatures")), std::format("{}/{}", st.found, st.total), ok ? rgba(soft, 1.f) : amber(1.f));
    monoPair(d, snap({lx, ly + lineH * 2.f}), w, lowered(i18n::tr("Active")), std::format("{}/{}", on, list.size()), on ? accent(1.f) : rgba(soft, 1.f));
    monoPair(d, snap({lx, ly + lineH * 3.f}), w, lowered(i18n::tr("Menu")), lowered(keyName(input::menuKey())), rgba(soft, 1.f));

    if (railRow("info", ia, ib, selected == infoPanel, i18n::tr("Info & Key"), "")) selected = infoPanel;
}

// a module's switch in its list row; it greys out with the module
bool rowSwitch(const char* id, ImVec2 p, Module* m) {
    ImGui::SetCursorScreenPos(p);
    return toggle(id, m->enabled(), usable(m));
}

void moduleRow(Module* m, int index, ImVec2 a, ImVec2 b) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    bool picked = selected == index, live = usable(m);
    ImGui::PushID(index);
    ImGui::SetCursorScreenPos(a);
    ImGui::SetNextItemAllowOverlap();
    if (ImGui::InvisibleButton("row", b - a)) selected = index;
    float h = fadeTo(ImGui::GetItemID(), ImGui::IsItemHovered());
    float r = 10.f * sc;
    if (picked) {
        // the picked row is lifted: a soft top-down gradient, a light edge and a white rim along its top
        gradientRect(d, a, b, pickedTop, pickedBottom, a, {a.x, b.y}, r);
        d->AddRect(a, b, rgba(pickedEdge, 1.f), r, 0, 1.f);
        hline(d, a.x + r, b.x - r, a.y + 1.f, rgba(white, 0.06f));
    } else if (h > 0.f) {
        d->AddRectFilled(a, b, rgba(rowHoverBg, h), r);
        d->AddRect(a, b, rgba(white, 0.03f * h), r, 0, 1.f);
    }
    float tick = fadeTo(ImGui::GetID("tick"), picked, 0.16f);
    float mid = std::round((a.y + b.y) * 0.5f);
    if (tick > 0.f) d->AddRectFilled({a.x, mid - 11.f * tick * sc}, {a.x + 2.f * sc, mid + 11.f * tick * sc}, accent(tick), 1.f * sc);

    float pad = 14.f * sc, sw = 34.f * sc, swH = 18.f * sc;
    float numW = 30.f * sc;
    float tx = a.x + pad + numW, room = b.x - pad - sw - 14.f * sc - tx;
    float on = fadeTo(ImGui::GetID("on"), m->enabled() && live, 0.16f);
    float ts = 15.f * sc, bs = 12.5f * sc;
    float ty = std::round(mid - (ts + 4.f * sc + bs) * 0.5f) - 1.f * sc;
    textAt(d, fontMono, 11.f * sc, snap({a.x + pad, ty + 3.f * sc}), mix(rgba(dim, live ? 1.f : 0.55f), accent(1.f), on),
           std::format("{:02}", number(index)));
    textFit(d, fontBold, ts, snap({tx, ty}), text(live ? 1.f : 0.5f), m->title(), room);
    const char* blurb = live ? i18n::tr(m->blurb().c_str()) : i18n::tr("Not available on this Minecraft version.");
    textFit(d, fontRegular, bs, snap({tx, ty + ts + 4.f * sc}), muted(live ? 0.95f : 0.6f), blurb, room);

    ImVec2 sp = snap({b.x - pad - sw, mid - swH * 0.5f});
    if (live) {
        ImGui::SetNextItemAllowOverlap();
        if (rowSwitch("switch", sp, m)) m->setEnabled(!m->enabled());
    } else {
        const char* unavailable = i18n::tr("n/a");
        ImVec2 nt = measure(fontMono, 11.f * sc, unavailable);
        textAt(d, fontMono, 11.f * sc, snap({b.x - pad - nt.x, mid - nt.y * 0.5f}), rgba(dim, 1.f), unavailable);
    }
    ImGui::PopID();
}

void searchBox(ImVec2 a, float width) {
    float sc = s(), h = 36.f * sc;
    ImGui::SetCursorScreenPos(a);
    // the edge brightens while you type; last frame's focus fade is enough for that
    float was = ImGui::GetStateStorage()->GetFloat(ImGui::GetID("##searchline"), 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {14.f * sc, (h - 14.5f * sc) * 0.5f});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.f * sc);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, vec4(searchBg));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, vec4(searchFocus));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, vec4(searchFocus));
    ImGui::PushStyleColor(ImGuiCol_Border, ImLerp(vec4(searchEdge), vec4(searchFocusEdge), was));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, vec4(dim));
    ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, ImVec4(0.95f, 0.55f, 0.70f, 0.30f));
    ImGui::PushFont(fontRegular, 14.5f * sc);
    ImGui::SetNextItemWidth(width);
    ImGui::InputTextWithHint("##search", i18n::tr("Search modules …"), search, sizeof(search));
    bool focused = ImGui::IsItemActive();
    ImGui::PopFont();
    ImGui::PopStyleColor(6);
    ImGui::PopStyleVar(3);
    ImDrawList* d = ImGui::GetWindowDrawList();
    hline(d, a.x + 10.f * sc, a.x + width - 10.f * sc, a.y + 1.f, rgba(white, 0.03f));
    // a pink hairline under the field while you type in it
    float f = fadeTo(ImGui::GetID("##searchline"), focused, 0.14f);
    if (f > 0.f) {
        float inset = 12.f * sc, cx = a.x + width * 0.5f, half = (width * 0.5f - inset) * f;
        d->AddRectFilled({cx - half, a.y + h - 1.f}, {cx + half, a.y + h}, accent(0.9f * f));
    }
}

void moduleList(ImVec2 a, ImVec2 b) {
    float sc = s();
    auto& list = modules::all();
    ImGui::SetCursorScreenPos(a);
    static int shownFilter = -1;
    if (std::exchange(shownFilter, category) != category) ImGui::SetNextWindowScroll({0.f, 0.f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.f, 0.f});
    if (ImGui::BeginChild("list", b - a, 0, ImGuiWindowFlags_NoBackground)) {
        ImDrawList* d = ImGui::GetWindowDrawList();
        ImVec2 o = ImGui::GetCursorScreenPos();
        float width = b.x - a.x - 10.f * sc, rowH = std::round(58.f * sc), gap = std::round(4.f * sc);
        float y = o.y;
        bool any = false;
        std::vector<int> shown;
        shown.reserve(list.size());
        for (int c = 1; c < categoryCount; c++) {
            if (category > 0 && category != c) continue;
            shown.clear();
            for (int i = 0; i < int(list.size()); i++)
                if (list[size_t(i)]->category() == categories[c] && matches(list[size_t(i)])) shown.push_back(i);
            if (shown.empty()) continue;
            if (any) y += 14.f * sc;
            any = true;
            float hs = 22.f * sc;
            const char* title = i18n::tr(categories[c]);
            textAt(d, fontSerif, hs, snap({o.x + 14.f * sc, y}), text(1.f), title);
            std::string n = std::format("{:02}", shown.size());
            ImVec2 nt = measure(fontMono, 11.f * sc, n);
            float base = y + hs * 0.62f;
            textAt(d, fontMono, 11.f * sc, snap({o.x + width - 14.f * sc - nt.x, base - nt.y * 0.5f}), rgba(dim, 1.f), n);
            float r0 = o.x + 14.f * sc + measure(fontSerif, hs, title).x + 10.f * sc, r1 = o.x + width - 14.f * sc - nt.x - 10.f * sc;
            if (r1 > r0) {
                float ry = std::floor(base + 1.f * sc);
                d->AddRectFilledMultiColor({r0, ry}, {r1, ry + 1.f}, rgba(sectionRule, 1.f), rgba(sectionRule, 0.35f), rgba(sectionRule, 0.35f), rgba(sectionRule, 1.f));
            }
            y += hs + 12.f * sc;
            for (int k : shown) {
                ImVec2 rowStart = snap({o.x, y}), rowEnd = snap({o.x + width, y + rowH});
                if (ImGui::IsRectVisible(rowStart, rowEnd)) moduleRow(list[size_t(k)], k, rowStart, rowEnd);
                y += rowH + gap;
            }
        }
        if (!any) textAt(d, fontRegular, body * sc, snap({o.x + 14.f * sc, y + 8.f * sc}), muted(1.f), i18n::tr("No module matches your search."));
        ImGui::SetCursorScreenPos({o.x, o.y});
        ImGui::Dummy({1.f, y - o.y + 8.f * sc});
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

// the loader's crystals in the right of the card's head, faded into the card so no edge of the picture shows
void pageHero(ImDrawList* d, ImVec2 a, ImVec2 b, float rounding, unsigned ground) {
    float sc = s(), w = b.x - a.x;
    loadHero();
    float bw = w * 0.78f, bh = 192.f * sc, bl = b.x + 14.f * sc - bw, bt = a.y - 8.f * sc;
    if (hero) {
        // cover the box like CSS object-fit, anchored at 86 % / 44 %, then cut the box to the head
        float iw = float(hero->Width), ih = float(hero->Height), k = std::max(bw / iw, bh / ih);
        float us = bw / k / iw, vs = bh / k / ih, u0 = 0.86f * (1.f - us), v0 = 0.44f * (1.f - vs);
        ImVec2 ia{bl, a.y}, ib{b.x, std::min(b.y, bt + bh)};
        auto uv = [&](ImVec2 p) { return ImVec2{u0 + (p.x - bl) / bw * us, v0 + (p.y - bt) / bh * vs}; };
        d->AddImageRounded(hero->GetTexRef(), ia, ib, uv(ia), uv(ib), rgba(white, 0.72f), rounding, ImDrawFlags_RoundCornersTopRight);
    }
    // the fades stay out of the card's rounded top corners
    ImVec2 lo{a.x + rounding, a.y}, hi{b.x - rounding, a.y + rounding};
    std::initializer_list<Stop> across = {{0.f, ground, 1.f}, {0.26f, ground, 0.88f}, {0.54f, ground, 0.36f}, {0.84f, ground, 0.04f}, {1.f, ground, 0.22f}};
    fadeRect(d, a, b, ground, across, false, {bl, a.y + rounding}, b);
    fadeRect(d, a, b, ground, across, false, {std::max(bl, lo.x), a.y}, hi);
    std::initializer_list<Stop> down = {{0.f, ground, 0.14f}, {0.32f, ground, 0.f}, {0.78f, ground, 0.72f}, {1.f, ground, 1.f}};
    fadeRect(d, a, b, ground, down, true, {a.x, a.y + rounding}, b);
    fadeRect(d, a, b, ground, down, true, lo, hi);
}

void closeChip(ImDrawList* d, ImVec2 topRight) {
    float sc = s(), size = 11.f * sc;
    ImVec2 t = measure(fontMono, size, "esc");
    float cw = 26.f * sc, h = 26.f * sc, gap = 10.f * sc;
    ImVec2 a{topRight.x - cw - gap - t.x, topRight.y}, b{topRight.x, topRight.y + h};
    ImGui::SetCursorScreenPos(a);
    if (ImGui::InvisibleButton("close", b - a)) ui::toggleMenu(false);
    float hot = fadeTo(ImGui::GetItemID(), ImGui::IsItemHovered());
    float mid = std::round((a.y + b.y) * 0.5f);
    textAt(d, fontMono, size, snap({a.x, mid - t.y * 0.5f}), mix(rgba(dim, 1.f), text(1.f), hot), "esc");
    ImVec2 c{b.x - cw * 0.5f, mid};
    d->AddCircleFilled(c, cw * 0.5f, mix(rgba(orb, 0.82f), panel(1.f), hot));
    d->AddCircle(c, cw * 0.5f, mix(rgba(orbEdge, 1.f), rgba(edge, 1.f), hot), 0, 1.f);
    cross(d, c, 3.8f * sc, mix(muted(1.f), text(1.f), hot));
}

void modulePage(Module* m) {
    if (!m->warning().empty()) {
        warning(m->warning().c_str());
        ImGui::Spacing();
    }
    if (!usable(m)) {
        paragraph(i18n::tr("A signature is missing on this Minecraft version, so the module is off. A Facet update brings it back."), bad(1.f),
                  note * s());
        return;
    }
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
    return {std::round(t.x + 26.f * sc), std::round(t.y + 12.f * sc)};
}

}

void rowLabel(const char* label, float height) {
    float size = body * s();
    ImVec2 p = ImGui::GetCursorScreenPos();
    textAt(ImGui::GetWindowDrawList(), fontRegular, size, snap({p.x, p.y + (height - size) * 0.5f}), text(0.92f), i18n::tr(label));
}

namespace {

void outlineButton(ImVec2 p, ImVec2 box, const char* shown, bool hovered, bool held) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float r = 8.f * sc;
    float h = fadeTo(ImGui::GetItemID(), hovered);
    d->AddRectFilled(p, p + box, held ? rgba(chipHeld, 1.f) : mix(rgba(field, 1.f), rgba(chipHover, 1.f), h), r);
    d->AddRect(p, p + box, mix(rgba(hairline, 1.f), rgba(edge, 1.f), h), r, 0, 1.f);
    ImVec2 t = measure(fontRegular, note * sc, shown);
    textAt(d, fontRegular, note * sc, snap({p.x + (box.x - t.x) * 0.5f, p.y + (box.y - t.y) * 0.5f}), text(0.88f + 0.12f * h), shown);
}

bool rawButton(const char* id, const char* shown) {
    ImVec2 box = buttonSize(shown);
    ImVec2 p = snap(ImGui::GetCursorScreenPos());
    bool pressed = ImGui::InvisibleButton(id, box);
    outlineButton(p, box, shown, ImGui::IsItemHovered(), ImGui::IsItemActive());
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

// what reaches the screen, read from the Presents Facet forwards, not from the settings
std::string vsyncState(const frames::Live& live) {
    if (!frames::count()) return i18n::tr("unknown");
    if (live.unsynced > 0.98f) return i18n::tr(live.asked > 0.5f ? "Off through Facet" : "Off");
    if (live.unsynced < 0.02f) return i18n::tr("On");
    return i18n::fmt("Off on {:.0f} % of frames", live.unsynced * 100.f);
}

void videoRows() {
    float sc = s();
    frames::Live live = frames::live();
    auto response = gameopts::inputResponse();
    stat("VSync", vsyncState(live), live.unsynced > 0.98f ? good(1.f) : 0);
    // the game's own rule: improved input response is not used while its VSync is off
    if (!gameopts::available()) stat("Input response", i18n::tr("not readable on this version"), amber(1.f));
    else if (response.option < 0) stat("Input response", i18n::tr("read once you are in a world"));
    else if (response.option && response.vsync == 0) stat("Input response", i18n::tr("On, but unused: the game's VSync is off"), amber(1.f));
    else if (response.option && response.running) stat("Input response", i18n::tr("On, in use by the game"), good(1.f));
    else if (response.option) stat("Input response", i18n::tr("On, but the game has not started it"), amber(1.f));
    else stat("Input response", i18n::tr("Off"));
    ImGui::Dummy({0.f, 4.f * sc});

    // without video.ini the switches show what the game does now; before its options can be read in a world, what
    // options.txt said, so that the first click does not turn the other switch off
    video::Choice c;
    if (auto chosen = client::videoChoice()) c = *chosen;
    else {
        c = client::gameVideo().value_or(video::Choice{});
        if (frames::count()) c.vsync = live.unsynced < 0.5f;
        if (response.option >= 0) c.inputResponse = response.option == 1;
    }
    bool changed = false;
    if (toggleRow("VSync", c.vsync)) {
        c.vsync = !c.vsync;
        changed = true;
    }
    if (toggleRow("Improved input response", c.inputResponse)) {
        c.inputResponse = !c.inputResponse;
        changed = true;
    }
    if (changed) client::chooseVideo(c);
    hint("Both apply at once. With VSync off and improved input response on, the game's own VSync stays on and Facet sends every frame without sync, so the game keeps its input response. Without Facet the game then runs with VSync. OderSo's VSync buttons are not needed.");
}

void infoPage() {
    float sc = s();
    applyPickedKey();
    auto st = sigs::stats();
    stat("Minecraft", st.game.empty() ? i18n::tr("unknown") : st.game);
    bool older = !st.matched.empty() && st.matched != st.game;
    std::string found = older ? i18n::fmt("{} of {} found (from {})", st.found, st.total, st.matched)
                              : i18n::fmt("{} of {} found", st.found, st.total);
    stat("Signatures", found, st.total && st.found == st.total ? good(1.f) : amber(1.f));
    stat("Input", i18n::tr(gameinput::active() ? "GameInput, blocked in the menu" : "Window messages"));
    stat("Overlay", i18n::fmt("{:.2f} ms per frame", dx::overlayMs()));
    videoRows();
    divider();

    languageRow();
    ImGui::Dummy({0.f, 4.f * sc});
    bool waiting = input::capturingKey();
    std::string key = waiting ? i18n::tr("Press a key …") : keyName(input::menuKey());
    if (rawButtonRow("##menuKey", "Menu key", key.c_str()) && !waiting) {
        keyMessage = nullptr;
        input::captureKey(onKey);
    }
    if (keyMessage) warning(keyMessage);
    ImGui::Dummy({0.f, 4.f * sc});
    if (buttonRow("Ctrl+End works in game too", "Unload Facet")) client::requestUnload();
}

// the right page: crystals and a serif title on top, the module's switch, then its settings in a scrolling area
void page(ImVec2 a, ImVec2 b) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    auto& list = modules::all();
    Module* m = selected >= 0 ? list[size_t(selected)] : nullptr;
    float r = 12.f * sc, heroH = std::round(148.f * sc);
    // the card: a soft shadow under it, a top-down gradient, the crystals, a light edge, a white inner rim and a top rim
    // that warms into pink towards the right
    for (int i = 1; i <= 3; i++) {
        float g = float(i) * 4.f * sc;
        d->AddRectFilled({a.x - g * 0.5f, a.y + g * 0.6f}, {b.x + g * 0.5f, b.y + g * 1.2f}, rgba(0x000000, 0.05f), r + g);
    }
    gradientRect(d, a, b, pageTop, pageBottom, a, {a.x, b.y}, r);
    pageHero(d, a, {b.x, a.y + heroH}, r, lerpRgb(pageTop, pageBottom, heroH / std::max(1.f, b.y - a.y)));
    d->AddRect(a, b, rgba(pageEdge, 1.f), r, 0, 1.f);
    hline(d, a.x + r, b.x - r, a.y + 1.f, rgba(white, 0.07f));
    rim(d, a.x + 16.f * sc, b.x - 16.f * sc, a.y, {{0.f, white, 0.f}, {0.45f, white, 0.12f}, {0.84f, pink, 0.45f}, {1.f, pink, 0.f}});
    ImGui::PushID("page");
    closeChip(d, snap({b.x - 14.f * sc, a.y + 14.f * sc}));

    static int shownPage = 0;
    if (std::exchange(shownPage, selected) != selected) pageIn = 0.f;
    pageIn = std::min(1.f, pageIn + ImGui::GetIO().DeltaTime / 0.16f);
    float k = 1.f - (1.f - pageIn) * (1.f - pageIn);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (0.25f + 0.75f * k));
    float rise = std::round((1.f - k) * 6.f * sc);

    float pad = 26.f * sc, x = a.x + pad;
    std::string meta = m ? std::format("{} · {:02}", lowered(i18n::tr(m->category().c_str())), number(selected)) : std::string("facet " FACET_VERSION);
    float titleSize = 40.f * sc;
    float ty = a.y + heroH - titleSize - 13.f * sc + rise;
    tracked(d, fontMono, 10.5f * sc, snap({x, ty - 17.f * sc}), accent(0.95f), upper(meta), 1.05f * sc);
    textFit(d, fontSerif, titleSize, snap({x, ty}), text(1.f), m ? m->title() : i18n::tr("Info & Key"), b.x - pad - x);

    float y = a.y + heroH + 8.f * sc + rise;
    float about = body * sc;
    float textW = b.x - pad - x;
    y += aboutText(d, {x, y}, textW, m ? i18n::tr(m->about().c_str()) : i18n::tr("Facet runs next to OderSo, takes none of its keys and only reads the game itself."),
                   text(0.68f), about) + 12.f * sc;

    if (m) {
        // the module's state on one line, its switch at the end; while on, a pink wash from the left and a pink edge
        float rowH = 42.f * sc, rr = 10.f * sc;
        ImVec2 ra = snap({x, y}), rb = snap({b.x - pad, y + rowH});
        bool live = usable(m);
        float mid = std::round((ra.y + rb.y) * 0.5f);
        float on = fadeTo(ImGui::GetID("state"), m->enabled() && live, 0.16f);
        gradientRect(d, ra, rb, lerpRgb(stateBg, stateOnFrom, on), stateBg, ra, {ra.x + (rb.x - ra.x) * 0.55f, ra.y}, rr);
        d->AddRect(ra, rb, mix(rgba(stateEdge, 1.f), accent(0.28f), on), rr, 0, 1.f);
        hline(d, ra.x + rr, rb.x - rr, ra.y + 1.f, rgba(white, 0.04f));
        ImVec2 dot{ra.x + 17.f * sc, float(mid)};
        if (on > 0.f) d->AddCircleFilled(dot, 6.f * sc, accent(0.2f * on));
        d->AddCircleFilled(dot, 3.f * sc, live ? mix(rgba(dim, 1.f), accent(1.f), on) : rgba(edge, 1.f));
        const char* label = i18n::tr(!live ? "Not available" : m->enabled() ? "Enabled" : "Disabled");
        float ls = 14.f * sc;
        textAt(d, fontRegular, ls, snap({ra.x + 30.f * sc, mid - ls * 0.62f}), text(live ? 0.95f : 0.5f), label);
        ImGui::SetCursorScreenPos(snap({rb.x - 12.f * sc - 34.f * sc, mid - 9.f * sc}));
        if (toggle("enabled", m->enabled(), live)) m->setEnabled(!m->enabled());
        y = rb.y + 14.f * sc;
    }

    // the area reaches 14 px past the text column so its scrollbar sits beside the switches, not on them
    float gutter = std::round(14.f * sc);
    ImVec2 c0 = snap({x, y}), c1 = snap({b.x - pad + gutter, b.y - 6.f * sc});
    ImGui::SetCursorScreenPos(c0);
    static int scrolledPage = 0;
    if (std::exchange(scrolledPage, selected) != selected) ImGui::SetNextWindowScroll({0.f, 0.f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.f, 0.f});
    if (ImGui::BeginChild("settings", {c1.x - c0.x, std::max(1.f, c1.y - c0.y)}, 0, ImGuiWindowFlags_NoBackground)) {
        ImGuiWindow* w = ImGui::GetCurrentWindow();
        float right = std::min(w->WorkRect.Max.x, c1.x - gutter);
        w->WorkRect.Max.x = w->ContentRegionRect.Max.x = right;
        if (m) modulePage(m);
        else infoPage();
        ImGui::Dummy({0.f, 10.f * sc});
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleVar();
    ImGui::PopID();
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
        fontSerif = embeddedFont(1);
        fontRegular = fontBrand ? fontBrand : loadFont({L"segoeui.ttf", L"arial.ttf"});
        fontBold = fontBrandBold ? fontBrandBold : loadFont({L"seguisb.ttf", L"segoeuib.ttf", L"arialbd.ttf"});
        if (!fontRegular) fontRegular = io.Fonts->AddFontDefaultVector();
        if (!fontBold) fontBold = fontRegular;
        if (!fontMono) fontMono = fontRegular;
        if (!fontSerif) fontSerif = fontBold;
        io.FontDefault = fontRegular;
    }
    ImGuiStyle style;
    style.WindowPadding = {10.f, 8.f};
    style.WindowBorderSize = 0.f;
    style.ChildBorderSize = 0.f;
    style.PopupBorderSize = 1.f;
    style.PopupRounding = 8.f;
    style.ItemSpacing = {8.f, 8.f};
    style.ScrollbarSize = 5.f;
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

ImU32 accent(float a) { return rgba(pink, a); }
ImU32 accent2(float a) { return rgba(pinkLight, a); }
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
    ImVec2 size{std::round(34.f * sc), std::round(18.f * sc)};
    ImVec2 p = snap(ImGui::GetCursorScreenPos());
    bool clicked = ImGui::InvisibleButton(id, size) && usable;
    bool hovered = usable && ImGui::IsItemHovered();
    float k = fadeTo(ImGui::GetItemID(), on, 0.14f);
    float hk = fadeTo(ImGui::GetID("hover"), hovered);
    float a = usable ? 1.f : 0.4f;
    ImU32 bar = mix(mix(rgba(track, a), rgba(trackHover, a), hk), mix(accent(a), accent2(a), hk), k);
    ImU32 knob = mix(mix(rgba(dim, a), rgba(dimHover, a), hk), panel(a), k);
    float r = size.y * 0.5f;
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, p + size, bar, r);
    if (k > 0.f) hline(d, p.x + r, p.x + size.x - r, p.y, rgba(white, 0.25f * k * a));
    d->AddCircleFilled({p.x + r + (size.x - r * 2.f) * k, p.y + r}, r - 3.f * sc, knob);
    return clicked;
}

bool toggleRow(const char* label, bool on, bool usable) {
    float sc = s();
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    float size = 14.5f * sc, h = std::round(18.f * sc);
    ImGui::GetWindowDrawList()->AddText(fontRegular, size, snap({p.x, p.y + (h - size) * 0.5f - 1.f * sc}), text(usable ? 0.9f : 0.42f),
                                        i18n::tr(label));
    ImGui::SetCursorScreenPos({p.x + width - std::round(34.f * sc), p.y});
    bool clicked = toggle(label, on, usable);
    ImGui::Dummy({0.f, 6.f * sc});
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
        bool on = picked == i;
        float k = fadeTo(ImGui::GetItemID(), on, 0.14f), h = fadeTo(ImGui::GetID("hover"), hover);
        ImGui::PopID();
        float r = std::floor(box.y * 0.5f);
        ImVec2 at{std::round(p.x + (box.x - ts.x) * 0.5f), std::round(p.y + (box.y - ts.y) * 0.5f)};
        // picked: a pink tint, a pink edge and light pink type; the others are only an outline
        d->AddRectFilled(p, q, mix(mix(rgba(field, 1.f), rgba(hover, 1.f), h), accent(0.16f), k), r);
        d->AddRect(p, q, mix(mix(line(1.f), rgba(edge, 1.f), h), accent(0.6f), k), r, 0, 1.f);
        textAt(d, k > 0.5f ? fontBold : fontRegular, size, at, mix(mix(muted(1.f), text(1.f), h), accent2(1.f), k), label);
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
    float sc = s(), r = 8.f * sc, step = r * 2.f + 8.f * sc, ring = std::ceil(4.f * sc);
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
        if (on) d->AddCircle(c, r + 3.f * sc, text(0.95f), 0, 1.5f * sc);
        else if (hover) d->AddCircle(c, r + 2.f * sc, text(0.35f), 0, 1.f * sc);
        if (hover) ImGui::SetTooltip("%s", i18n::tr(colors[size_t(i)].name));
        if (pressed && !on) {
            picked = i;
            changed = true;
        }
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(row);
    ImGui::Dummy({float(colors.size()) * step - 8.f * sc + ring * 2.f, r * 2.f + ring * 2.f});
    return changed;
}

namespace {

// label on the left, the value in mono on the right, a thin track below with a pink fill and a small knob
struct Track {
    ImVec2 a;
    float width, left, right;
};

Track sliderHead(const char* label, const char* shown) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    float size = 14.5f * sc, vs = 11.5f * sc;
    ImVec2 vt = measure(fontMono, vs, shown);
    ImVec2 chipBox{std::round(vt.x + 16.f * sc), std::round(vs + 7.f * sc)};
    float headH = std::max(size, chipBox.y);
    textAt(d, fontRegular, size, snap({p.x, p.y + (headH - size) * 0.5f - 1.f * sc}), text(0.9f), i18n::tr(label));
    ImVec2 ca = snap({p.x + width - chipBox.x, p.y}), cb = ca + chipBox;
    d->AddRectFilled(ca, cb, rgba(valueBg, 1.f), 6.f * sc);
    d->AddRect(ca, cb, rgba(valueEdge, 1.f), 6.f * sc, 0, 1.f);
    textAt(d, fontMono, vs, snap({ca.x + 8.f * sc, ca.y + (chipBox.y - vs) * 0.5f - 1.f * sc}), text(1.f), shown);
    ImGui::Dummy({width, headH + 1.f * sc});
    ImVec2 a = ImGui::GetCursorScreenPos();
    float knobR = 7.5f * sc + 3.f * sc;
    return {a, width, a.x + knobR, a.x + width - knobR};
}

constexpr float trackH = 22.f;

void sliderTrack(const Track& t, float from, float x, bool hot) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float cy = std::round(t.a.y + trackH * sc * 0.5f), th = 2.f * sc;
    float x0 = t.a.x + 3.f * sc, x1 = t.a.x + t.width - 3.f * sc;
    d->AddRectFilled({x0, cy - th}, {x1, cy + th}, rgba(track, 1.f), th);
    d->AddRectFilled({std::min(from, x), cy - th}, {std::max(from, x), cy + th}, accent(1.f), th);
    d->AddRect({x0, cy - th}, {x1, cy + th}, rgba(white, 0.05f), th, 0, 1.f);
    // five ticks under the track mark the scale
    float tx0 = t.a.x + 6.f * sc, tx1 = t.a.x + t.width - 6.f * sc - 1.f, ty = std::floor(t.a.y + trackH * sc + 5.f * sc);
    for (int i = 0; i < 5; i++) vline(d, tx0 + (tx1 - tx0) * float(i) / 4.f, ty, ty + 4.f * sc, rgba(tickMark, 1.f));
    float k = fadeTo(ImGui::GetItemID(), hot);
    float knobR = (7.5f + 0.75f * k) * sc;
    d->AddCircleFilled({x, cy}, knobR + 2.f * sc, rgba(knobHalo, 0.9f));
    d->AddCircleFilled({x, cy}, knobR, accent(1.f));
    d->AddCircleFilled({x, cy}, knobR - 2.5f * sc, rgba(knobGround, 1.f));
    d->AddCircle({x, cy}, knobR + 4.f * sc, accent(0.3f * k), 0, 1.f * sc);
}

}

bool slider(const char* label, int* value, int min, int max, const char* format) {
    float sc = s();
    char shown[32];
    std::snprintf(shown, sizeof(shown), format, *value);
    Track t = sliderHead(label, shown);
    ImGui::InvisibleButton(label, {t.width, trackH * sc});
    bool changed = false;
    if (ImGui::IsItemActive() && t.right > t.left) {
        float k = std::clamp((ImGui::GetIO().MousePos.x - t.left) / (t.right - t.left), 0.f, 1.f);
        int step = max - min > 400 ? 10 : 1;
        int v = std::clamp(min + int(std::round(k * float(max - min) / float(step))) * step, min, max);
        if (v != *value) {
            *value = v;
            changed = true;
        }
    }
    float k = float(*value - min) / float(std::max(1, max - min));
    sliderTrack(t, t.a.x + 3.f * sc, t.left + (t.right - t.left) * k, ImGui::IsItemHovered() || ImGui::IsItemActive());
    ImGui::Dummy({0.f, 4.f * sc});
    return changed;
}

bool sliderf(const char* label, float* value, float min, float max, float step, float reset, const char* format) {
    float sc = s();
    char shown[32];
    std::snprintf(shown, sizeof(shown), format, *value);
    // the dragged row stays solid on its own plate while the rest of the menu turns see-through, so its value
    // stays readable over the game
    bool held = ImGui::GetActiveID() == ImGui::GetID(label) && fade < 1.f;
    if (held) {
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x, pad = 8.f * sc;
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, openAlpha);
        ImGui::GetWindowDrawList()->AddRectFilled({p.x - pad, p.y - pad}, {p.x + w + pad, p.y + 50.f * sc + pad}, rgba(base, 0.96f), 10.f * sc);
    }
    Track t = sliderHead(label, shown);
    ImGui::InvisibleButton(label, {t.width, trackH * sc});
    float before = *value;
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
        *value = reset;
        ImGui::ClearActiveID();
    } else if (ImGui::IsItemActive()) {
        if (t.right > t.left) {
            float k = std::clamp((ImGui::GetIO().MousePos.x - t.left) / (t.right - t.left), 0.f, 1.f);
            *value = std::clamp(min + std::round(k * (max - min) / step) * step, min, max);
        }
        fadeAsked = true;
    }
    float k = (*value - min) / std::max(step, max - min);
    float x = t.left + (t.right - t.left) * k;
    float from = min < 0.f && max > 0.f ? t.left + (t.right - t.left) * (-min / (max - min)) : t.a.x + 3.f * sc;
    sliderTrack(t, from, x, ImGui::IsItemHovered() || ImGui::IsItemActive());
    if (held) ImGui::PopStyleVar();
    ImGui::Dummy({0.f, 4.f * sc});
    return *value != before;
}

bool button(const char* label) {
    const char* shown = i18n::tr(label);
    ImVec2 box = buttonSize(shown);
    ImVec2 p = snap(ImGui::GetCursorScreenPos());
    bool pressed = ImGui::InvisibleButton(label, box);
    outlineButton(p, box, shown, ImGui::IsItemHovered(), ImGui::IsItemActive());
    return pressed;
}

void hint(const char* t) { paragraph(i18n::tr(t), muted(1.f), note * s()); }

void warning(const char* t) {
    float sc = s();
    float size = 13.f * sc, r = 9.f * sc, left = 15.f * sc, right = 12.f * sc, padY = 8.f * sc;
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float width = ImGui::GetContentRegionAvail().x, textW = std::max(size, width - left - right);
    const char* shown = i18n::tr(t);
    float textH = aboutText(nullptr, {}, textW, shown, 0, size);
    ImVec2 a = snap(p), b = snap({p.x + width, p.y + textH + padY * 2.f});
    d->AddRectFilled(a, b, amber(0.055f), r);
    d->AddRect(a, b, amber(0.2f), r, 0, 1.f);
    d->AddRectFilled({a.x, a.y + r}, {a.x + 2.f * sc, b.y - r}, amber(1.f));
    aboutText(d, {a.x + left, a.y + padY}, textW, shown, amber(1.f), size);
    ImGui::Dummy({width, b.y - a.y + 1.f * sc});
}

void stat(const char* label, const std::string& value, ImU32 color) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    static ImGuiID runWindow = 0;
    static int runFrame = -1;
    static float runEnd = 0.f;
    ImGuiID window = ImGui::GetCurrentWindow()->ID;
    bool next = runWindow == window && runFrame == ImGui::GetFrameCount() && std::fabs(p.y - runEnd) < 0.5f;
    float top = p.y;
    if (next) hline(d, p.x, p.x + width, p.y, rgba(statRule, 0.65f));
    else {
        hline(d, p.x, p.x + width, p.y + 4.f * sc, rgba(statRule, 1.f));
        tracked(d, fontMono, 10.f * sc, snap({p.x, p.y + 14.f * sc}), rgba(dim, 1.f), upper(i18n::tr("Live session")), 1.2f * sc);
        p.y += 30.f * sc;
    }
    float size = 14.f * sc, vs = 12.5f * sc, rowH = std::round(size * leading + 12.f * sc);
    float mid = p.y + rowH * 0.5f;
    ImVec2 vt = measure(fontMono, vs, value);
    textAt(d, fontRegular, size, snap({p.x, mid - size * 0.6f}), muted(1.f), i18n::tr(label));
    textAt(d, fontMono, vs, snap({p.x + width - vt.x, mid - vs * 0.58f}), color ? color : text(1.f), value);
    ImGui::Dummy({width, std::max(1.f, p.y + rowH - top - ImGui::GetStyle().ItemSpacing.y)});
    runWindow = window;
    runFrame = ImGui::GetFrameCount();
    runEnd = ImGui::GetCursorScreenPos().y;
}

// a small section title with a hairline running to the edge
void heading(const char* t) {
    float sc = s();
    ImGui::Dummy({0.f, 6.f * sc});
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float width = ImGui::GetContentRegionAvail().x, size = 13.f * sc;
    const char* shown = i18n::tr(t);
    ImVec2 tt = measure(fontBold, size, shown);
    textAt(d, fontBold, size, snap(p), text(0.96f), shown);
    float lx = p.x + tt.x + 12.f * sc;
    if (lx < p.x + width) hline(d, lx, p.x + width, p.y + std::round(tt.y * 0.55f), line(1.f));
    ImGui::Dummy({width, tt.y + 6.f * sc});
}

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

namespace {

void welcomeHero(ImDrawList* d, ImVec2 a, ImVec2 b, float rounding, float alpha) {
    loadHero();
    if (!hero) return;
    float sc = s();
    ImVec2 size{210.f * sc, 120.f * sc}, origin = a - ImVec2{18.f * sc, 14.f * sc};
    ImVec2 image{float(hero->Width), float(hero->Height)};
    float scale = std::max(size.x / image.x, size.y / image.y);
    ImVec2 span = size / (image * scale);
    ImVec2 offset = (ImVec2{1.f, 1.f} - span) * ImVec2{0.78f, 0.42f};
    b = ImMin(b, origin + size);
    auto uv = [&](ImVec2 p) { return offset + (p - origin) / size * span; };
    int start = d->VtxBuffer.Size;
    d->AddImageRounded(hero->GetTexRef(), a, b, uv(a), uv(b), rgba(white, 0.34f * alpha), rounding, ImDrawFlags_RoundCornersLeft);
    for (int i = start; i < d->VtxBuffer.Size; ++i) {
        auto& vertex = d->VtxBuffer[i];
        float opacity = std::clamp((b.x - vertex.pos.x) / (b.x - a.x), 0.f, 1.f);
        unsigned value = unsigned(float(vertex.col >> IM_COL32_A_SHIFT) * opacity);
        vertex.col = (vertex.col & ~IM_COL32_A_MASK) | (value << IM_COL32_A_SHIFT);
    }
}

}

void welcome(float alpha, float left) {
    if (alpha <= 0.f) return;
    float sc = s();
    ImDrawList* d = ImGui::GetForegroundDrawList();
    ImFont* face = fontBrand ? fontBrand : fontRegular;
    ImFont* faceBold = fontBrandBold ? fontBrandBold : fontBold;
    std::string title = i18n::tr("Loaded and ready"), key = keyName(input::menuKey()), rest = i18n::tr("opens the menu");
    std::string ready = std::string("FACET v" FACET_VERSION " · ") + i18n::tr("READY");
    float wordH = 24.f * sc, titleSize = 17.f * sc, keySize = 11.5f * sc, restSize = 13.5f * sc, readySize = 9.5f * sc;
    ImVec2 tt = measure(faceBold, titleSize, title);
    ImVec2 kt = measure(fontMono, keySize, key), rt = measure(face, restSize, rest);
    float wordW = logo::width(wordH);
    ImVec2 keyPad{9.f * sc, 3.f * sc};
    float chipW = kt.x + keyPad.x * 2.f, chipH = kt.y + keyPad.y * 2.f;
    float padX = 26.f * sc, padY = 17.f * sc, gap = 22.f * sc, rowGap = 6.f * sc;
    float readyW = tracked(nullptr, fontMono, readySize, {}, 0, ready, 1.15f * sc) + 10.f * sc;
    float textW = std::max({tt.x, readyW, chipW + 8.f * sc + rt.x});
    float w = padX + wordW + gap * 2.f + 1.f + textW + padX;
    float copyH = readySize + tt.y + chipH + rowGap * 2.f;
    float h = padY * 2.f + std::max(wordH, copyH) + 2.f * sc;
    float rounding = 13.f * sc;
    ImVec2 a = snap({(ImGui::GetIO().DisplaySize.x - w) * 0.5f, 26.f * sc - (1.f - alpha) * 12.f * sc}), b = snap({a.x + w, a.y + h});

    for (int i = 1; i <= 4; i++) {
        float g = float(i) * 2.5f * sc;
        d->AddRectFilled({a.x - g, a.y - g * 0.5f}, {b.x + g, b.y + g * 1.5f}, rgba(0x000000, 0.05f * alpha), rounding + g);
    }
    gradientRect(d, a, b, 0x18151D, 0x121016, a, {a.x, b.y}, rounding, 0, alpha);
    float sx = a.x + padX + wordW + gap;
    welcomeHero(d, a, {sx, b.y}, rounding, alpha);
    d->AddRect(a, b, rgba(0x332E3B, alpha), rounding, 0, 1.f);
    hline(d, a.x + rounding, b.x - rounding, a.y + 1.f, rgba(white, 0.08f * alpha));
    rim(d, a.x + 14.f * sc, b.x - 14.f * sc, a.y,
        {{0.f, white, 0.f}, {0.34f, white, 0.16f * alpha}, {0.76f, pink, 0.44f * alpha}, {1.f, pink, 0.f}});

    ImVec2 wp = snap({a.x + padX, (a.y + b.y - wordH) * 0.5f});
    logo::draw(d, wp, wordH, alpha, true);

    ImVec2 sepA{std::floor(sx), a.y + padY + 3.f * sc}, sepB{sepA.x + 1.f, b.y - padY - 3.f * sc};
    fadeRect(d, sepA, sepB, 0x373140, {{0.f, 0, 0.2f * alpha}, {0.5f, 0, alpha}, {1.f, 0, 0.2f * alpha}}, true, sepA, sepB);

    float x = std::floor(sx + 1.f + gap), y = std::round((a.y + b.y - copyH) * 0.5f);
    ImVec2 dot{x + 2.5f * sc, y + readySize * 0.5f};
    d->AddCircleFilled(dot, 5.f * sc, accent(0.20f * alpha));
    d->AddCircleFilled(dot, 2.5f * sc, accent(alpha));
    tracked(d, fontMono, readySize, {x + 10.f * sc, y}, accent(0.92f * alpha), ready, 1.15f * sc);
    float titleY = y + readySize + rowGap;
    textAt(d, faceBold, titleSize, {x, titleY}, text(alpha), title);
    ImVec2 ka = snap({x, titleY + tt.y + rowGap}), kb{ka.x + chipW, ka.y + chipH};
    float chipR = 6.f * sc;
    gradientRect(d, ka, kb, 0x25212C, 0x1C1922, ka, {ka.x, kb.y}, chipR, 0, alpha);
    d->AddRect(ka, kb, rgba(0x3F3949, alpha), chipR, 0, 1.f);
    hline(d, ka.x + chipR, kb.x - chipR, ka.y + 1.f, rgba(white, 0.09f * alpha));
    textAt(d, fontMono, keySize, {ka.x + keyPad.x, ka.y + keyPad.y}, rgba(0xF4F0F6, alpha), key);
    textAt(d, face, restSize, snap({kb.x + 8.f * sc, (ka.y + kb.y - rt.y) * 0.5f}), rgba(0xA59FA9, alpha), rest);

    ImVec2 bar{a.x + 16.f * sc, b.y - 2.f * sc}, end{b.x - 16.f * sc, b.y};
    d->AddRectFilled(bar, end, rgba(white, 0.05f * alpha), sc);
    if (left > 0.f) {
        ImVec2 tip{bar.x + (end.x - bar.x) * std::clamp(left, 0.f, 1.f), bar.y + sc};
        ImVec2 fillEnd{tip.x, end.y};
        gradientRect(d, bar, fillEnd, lerpRgb(0x121016, pink, 0.55f), 0xFAD0E1, bar, {tip.x, bar.y}, sc, 0, alpha);
        d->AddCircleFilled(tip, 2.f * sc, rgba(0xFFE3EE, alpha));
    }
}

void holdSolid() { fadeHeld = true; }

void menu(float openAlpha) {
    float sc = s();
    auto& io = ImGui::GetIO();
    bool see = fadeAsked && !fadeHeld;
    fade = see ? std::max(0.18f, fade - io.DeltaTime / 0.15f) : std::min(1.f, fade + io.DeltaTime / 0.15f);
    fadeAsked = fadeHeld = false;
    theme::openAlpha = openAlpha;
    float alpha = openAlpha * fade;
    auto& list = modules::all();
    if (selected >= int(list.size()) || selected < infoPanel) selected = list.empty() ? infoPanel : 0;
    static int prevSelected = 0;
    if (prevSelected == infoPanel && selected != infoPanel) {
        input::captureKey(nullptr);
        pickedKey.store(-1);
        keyMessage = nullptr;
    }
    prevSelected = selected;
    constexpr float designW = 1160.f, designH = 660.f;
    float maxW = std::max(320.f, io.DisplaySize.x - 24.f * sc);
    float maxH = std::max(240.f, io.DisplaySize.y - 24.f * sc);
    ImVec2 size{std::min(std::round(designW * sc), maxW), std::min(std::round(designH * sc), maxH)};
    // position slide uses openAlpha only so fading the menu during slider drags never shifts the window
    ImVec2 pos = snap({(io.DisplaySize.x - size.x) * 0.5f, (io.DisplaySize.y - size.y) * 0.5f + (1.f - openAlpha) * 12.f * sc});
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
        float fit = std::min(1.f, size.x / std::max(1.f, designW * sc));
        float rounding = 14.f * sc, railW = std::round(200.f * sc * fit), listW = std::round(380.f * sc * fit);
        // a deep, soft drop shadow in five steps, then the window, its edge, a white inner rim and the top rim
        for (int i = 1; i <= 5; i++) {
            float g = float(i) * 5.f * sc;
            d->AddRectFilled({p.x - g * 0.6f, p.y - g * 0.1f}, {q.x + g * 0.6f, q.y + g * 1.1f}, rgba(0x000000, 0.075f), rounding + g);
        }
        d->AddRectFilled(p, q, rgba(winBg, 1.f), rounding);
        sideRail(p, {p.x + railW, q.y}, rounding);
        d->AddRect(p, q, rgba(winEdge, 1.f), rounding, 0, 1.f);
        hline(d, p.x + rounding, q.x - rounding, p.y + 1.f, rgba(white, 0.07f));
        rim(d, p.x + 20.f * sc, q.x - 20.f * sc, p.y, {{0.f, white, 0.f}, {0.28f, white, 0.11f}, {0.72f, pink, 0.22f}, {1.f, pink, 0.f}});

        float lx = p.x + railW + 20.f * sc;
        float top = p.y + 18.f * sc;
        searchBox(snap({lx, top}), listW - 10.f * sc);
        moduleList(snap({lx, top + 36.f * sc + 18.f * sc}), snap({lx + listW, q.y - 4.f * sc}));
        page(snap({lx + listW + 16.f * sc, p.y + 18.f * sc}), snap({q.x - 18.f * sc, q.y - 18.f * sc}));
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
    {"On", "An"},
    {"Off", "Aus"},
    {"Off through Facet", "Aus über Facet"},
    {"Off on {:.0f} % of frames", "Aus bei {:.0f} % der Bilder"},
    {"Input response", "Eingabereaktion"},
    {"not readable on this version", "auf dieser Version nicht lesbar"},
    {"read once you are in a world", "wird in einer Welt gelesen"},
    {"On, in use by the game", "An, das Spiel nutzt sie"},
    {"On, but unused: the game's VSync is off", "An, aber ungenutzt: Spiel-VSync ist aus"},
    {"On, but the game has not started it", "An, aber das Spiel hat sie nicht gestartet"},
    {"Improved input response", "Verbesserte Eingabereaktion"},
    {"Both apply at once. With VSync off and improved input response on, the game's own VSync stays on and Facet sends every frame without sync, so the game keeps its input response. Without Facet the game then runs with VSync. OderSo's VSync buttons are not needed.",
     "Beides gilt sofort. Mit VSync aus und Eingabereaktion an bleibt das Spiel-VSync eingeschaltet und Facet schickt jedes Bild ohne Sync raus, damit das Spiel seine Eingabereaktion behält. Ohne Facet läuft das Spiel dann mit VSync. OderSos VSync-Knöpfe brauchst du nicht."},
    {"Modules", "Module"},
    {"Live session", "Live-Werte"},
    {"All modules", "Alle Module"},
    {"Crystal", "Crystal"},
    {"Totem", "Totem"},
    {"Visual", "Optik"},
    {"Utility", "Extras"},
    {"Menu", "Menü"},
    {"Active", "Aktiv"},
    {"Enabled", "An"},
    {"Disabled", "Aus"},
    {"Not available on this Minecraft version.", "Auf dieser Minecraft-Version nicht verfügbar."},
    {"n/a", "n. v."},
    {"Search modules …", "Module suchen …"},
    {"No module matches your search.", "Kein Modul passt zu deiner Suche."},
    {"Loaded and ready", "Geladen und bereit"},
    {"READY", "BEREIT"},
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
