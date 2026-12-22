#include "Theme.hpp"
#include "About.hpp"
#include "Bind.hpp"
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
#include "Frost.hpp"
#include "Hud.hpp"
#include "Logo.hpp"
#include "Sparks.hpp"
#include "ProfilePage.hpp"
#include "Tour.hpp"

#include <imgui_internal.h>
#include "modules/Module.hpp"
#ifdef FACET_SHOTS
#include "modules/FightStats.hpp"
#include "modules/KillEffects.hpp"
#include "modules/PopSound.hpp"
#endif
#include "modules/Profiles.hpp"
#include "sig/Sigs.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string_view>
#include <cstdlib>
#include <unordered_map>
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

// Near-black glass panels the game shows through, black edges and hard shadows like the game's own screens, and a header
// in a deep shade of the accent, like the crystal's shaded facets. The accent marks what is on.
constexpr unsigned base = 0x141215, ground = 0x131116, outline = 0x050406, headDark = 0x0C0B0E;
constexpr unsigned chip = 0x262229, chipHover = 0x302B34, chipHeld = 0x1D1A20;
constexpr unsigned hairline = 0x2A272D, edge = 0x3A363D, track = 0x2C292F, trackHover = 0x37343A, statRule = 0x2A2531;
constexpr unsigned ink = 0xEDEAEE, grey = 0x9C969F, dim = 0x726C76, off = 0xA9A3AC, soft = 0xCFC9D2;
constexpr unsigned white = 0xFFFFFF, black = 0x000000, onTint = 0x1A0E14;

// the accent the player picked on the Look page or in the loader, and the header shade that goes with it
unsigned tint = scheme::accents[0].tint, tintLight = 0xF7B3CC, header = scheme::accents[0].header;
float rainbowHue = 0.f;

// ImGui sizes a font by ascent plus descent; for Segoe UI that is about 1.33 times the em size
constexpr float note = 13.5f, body = 15.f;
constexpr float leading = 1.3f;

ImU32 mix(ImU32 a, ImU32 b, float t) {
    ImVec4 x = ImGui::ColorConvertU32ToFloat4(a), y = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32({x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t, x.w + (y.w - x.w) * t});
}

unsigned mixRgb(unsigned a, unsigned b, float t) {
    auto ch = [&](int shift) {
        float x = float((a >> shift) & 0xFF), y = float((b >> shift) & 0xFF);
        return unsigned(std::lround(x + (y - x) * t)) << shift;
    };
    return ch(16) | ch(8) | ch(0);
}

ImVec4 vec4(unsigned hex) { return ImGui::ColorConvertU32ToFloat4(IM_COL32((hex >> 16) & 0xFF, (hex >> 8) & 0xFF, hex & 0xFF, 0xFF)); }

// the Look page: the menu's own part in config.json under menu.look, the accent and the animations in look.ini, which
// the loader shares
struct Look {
    // how much of the game shows through a panel, and how much the world behind the menu is darkened, in percent
    int glass = 45;
    int dim = 30;
    bool frost = true;
    bool snap = true;
    bool hints = true;
};
Look look;
scheme::Choice shared;
bool lookRead = false;
constexpr int glassMost = 80, dimMost = 80;

nlohmann::json& layout() {
    auto& menu = config::root()["menu"];
    if (!menu.is_object()) menu = nlohmann::json::object();
    return menu;
}

void readLook() {
    if (std::exchange(lookRead, true)) return;
    auto& menu = layout();
    const auto& j = menu.contains("look") ? menu["look"] : nlohmann::json();
    look.glass = std::clamp(config::read(j, "glass", look.glass), 0, glassMost);
    look.dim = std::clamp(config::read(j, "dim", look.dim), 0, dimMost);
    look.frost = config::read(j, "frost", true);
    look.snap = config::read(j, "snap", true);
    look.hints = config::read(j, "hints", true);
}

void saveLook() {
    layout()["look"] = {{"glass", look.glass}, {"dim", look.dim}, {"frost", look.frost}, {"snap", look.snap}, {"hints", look.hints}};
    config::touch();
}

void saveScheme() { client::chooseScheme(shared); }

// the colours for this frame
void applyLook() {
    readLook();
    shared = client::schemeChoice();
    if (shared.rainbow) {
        rainbowHue = scheme::rainbowHue(ImGui::GetTime());
        tint = scheme::rainbowTint(rainbowHue);
        header = scheme::rainbowHeader(rainbowHue);
    } else {
        tint = scheme::tintOf(shared);
        header = scheme::headerOf(shared);
    }
    tintLight = mixRgb(tint, white, 0.3f);
}

// with the rainbow on, each panel's header runs a little ahead of the one on its left
unsigned headerOf(int panel) {
    if (!shared.rainbow) return header;
    return scheme::rainbowHeader(rainbowHue + 0.05f * float(panel));
}

// how much of the game shows through the panels; the window keeps more body for its longer texts
float clearness() { return float(look.glass) / 100.f; }
float windowClearness() { return clearness() * 0.7f; }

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

std::vector<char> fallbackRegular, fallbackBold, fallbackMono;

std::vector<char> readFont(std::initializer_list<const wchar_t*> names) {
    wchar_t windows[MAX_PATH]{};
    if (!GetWindowsDirectoryW(windows, MAX_PATH)) return {};
    for (auto* name : names) {
        std::ifstream in(std::filesystem::path(windows) / L"Fonts" / name, std::ios::binary);
        if (!in) continue;
        std::vector<char> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!data.empty()) return data;
    }
    return {};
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

// While the menu is open, light text gets the game's own hard drop shadow, so it stays readable over the world behind
// the glass.
bool shadows = false;

void words(ImDrawList* d, ImFont* f, float size, ImVec2 p, ImU32 c, const char* begin, const char* end) {
    unsigned alpha = (c >> IM_COL32_A_SHIFT) & 0xFF;
    unsigned light = ((c >> IM_COL32_R_SHIFT) & 0xFF) + ((c >> IM_COL32_G_SHIFT) & 0xFF) + ((c >> IM_COL32_B_SHIFT) & 0xFF);
    if (shadows && alpha && light > 330u) {
        float o = std::max(1.f, std::round(s()));
        d->AddText(f, size, {p.x + o, p.y + o}, IM_COL32(0, 0, 0, alpha * 3 / 5), begin, end);
    }
    d->AddText(f, size, p, c, begin, end);
}

void textAt(ImDrawList* d, ImFont* f, float size, ImVec2 p, ImU32 c, std::string_view t) { words(d, f, size, p, c, t.data(), t.data() + t.size()); }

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
        words(d, f, size, {p.x, std::round(y + (lineH - size) * 0.5f)}, c, at, cut);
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
        if (d) words(d, fontRegular, size, {std::floor(p.x), std::round(y + (lineH - size) * 0.5f)}, c, at, cut);
        y += lineH;
        const char* next = cut;
        while (next < end && *next == ' ') next++;
        if (next < end && *next == '\n') next++;
        if (next == at) break;
        at = next;
    }
    return y - p.y;
}

// a 0..1 value per item that eases towards `on`, for hover and state fades without a jump
float fadeTo(ImGuiID id, bool on, float seconds = 0.12f) {
    float* t = ImGui::GetStateStorage()->GetFloatRef(id, on ? 1.f : 0.f);
    float step = ImGui::GetIO().DeltaTime / seconds;
    *t = on ? std::min(1.f, *t + step) : std::max(0.f, *t - step);
    return *t * *t * (3.f - 2.f * *t);
}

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

// The main client's default keys, which Facet never takes. OderSo: menu L, zoom C, freelook F, player list Tab, F3.
// Flarial: menu K, zoom C, freelook F, snap look V, player list Tab, F3, waypoints N, player notifier P, Hive stats O.
const char* keyConflict(int vk) {
    static constexpr int oderSo[] = {'L', 'C', 'F', VK_TAB, VK_F3};
    static constexpr int flarial[] = {'K', 'L', 'C', 'F', 'V', 'N', 'P', 'O', VK_TAB, VK_F3};
    static constexpr int game[] = {'W', 'A', 'S', 'D', 'E', 'Q', 'T', VK_SPACE, VK_LSHIFT, VK_LCONTROL, VK_RCONTROL,
                                   VK_LWIN, VK_RWIN, VK_ESCAPE, VK_RETURN, VK_BACK, VK_OEM_2, VK_F1, VK_F5, VK_F11};
    auto main = client::mainChoice().main;
    if (main == mainclient::Kind::oderso && std::ranges::find(oderSo, vk) != std::end(oderSo)) return "OderSo already uses this key.";
    if (main == mainclient::Kind::flarial && std::ranges::find(flarial, vk) != std::end(flarial)) return "Flarial already uses this key.";
    // the poll checks the menu key before Ctrl+End, so End as menu key would make unloading impossible
    if (vk == VK_END) return "Ctrl+End unloads Facet, so End can't open the menu.";
    if (std::ranges::find(game, vk) != std::end(game) || (vk >= '1' && vk <= '9')) return "You need this key in the game.";
    return nullptr;
}

namespace {

std::atomic<int> pickedKey{-1};
std::string keyMessage;
bool fadeAsked = false;
bool fadeHeld = false;
float fade = 1.f;
float openAlpha = 1.f;

void onKey(int vk) { pickedKey = vk; }

void applyPickedKey() {
    int vk = pickedKey.exchange(-1);
    if (vk <= 0) return;
    const char* clash = keyConflict(vk);
    keyMessage = clash ? i18n::tr(clash) : bind::takenBy(vk);
    if (!keyMessage.empty()) return;
    input::setMenuKey(vk);
    config::root()["menuKey"] = vk;
    config::touch();
}

constexpr const char* categories[] = {"Crystal", "Totem", "Combat", "Visual", "HUD", "Utility"};
constexpr int categoryCount = int(std::size(categories));
constexpr int infoPanel = -1, lookPanel = -2, profilesPanel = -3, nothing = -4;
// the module whose window is open, Info & Key, Look, or none
int selected = nothing;
char search[64]{};
// the window fades in when it opens or shows another page, and is as tall as its page was last frame
float windowIn = 0.f, windowTall = 0.f;

#ifdef FACET_SHOTS
// set by the shot tour for the next frame of the module window's page
float shotScroll = -1.f;
#endif

// screenshot builds (FACET_SHOTS) draw every module as usable, so pages can be checked outside the game
bool usable(const Module* m) {
#ifdef FACET_SHOTS
    (void)m;
    return true;
#else
    return m->available() && !m->yields();
#endif
}

int moduleFilter = 0;

std::string asciiLower(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) out.push_back(char(c >= 'A' && c <= 'Z' ? c + 32 : c));
    return out;
}

std::string buildSearchText(const Module* m) {
    std::string combined;
    auto add = [&](std::string_view part) {
        if (part.empty()) return;
        if (!combined.empty()) combined.push_back(' ');
        for (char c : part) combined.push_back(char(c >= 'A' && c <= 'Z' ? c + 32 : c));
    };
    add(m->title());
    add(m->category());
    add(i18n::tr(m->category().c_str()));
    add(m->blurb());
    add(i18n::tr(m->blurb().c_str()));
    return combined;
}

bool matchesPrepared(std::string_view hay, std::string_view lowerQuery) {
    std::string_view rest = lowerQuery;
    while (!rest.empty()) {
        auto end = rest.find(' ');
        auto word = rest.substr(0, end);
        if (!word.empty() && hay.find(word) == std::string_view::npos) return false;
        if (end == rest.npos) break;
        rest.remove_prefix(end + 1);
    }
    return true;
}

// Titles, categories and blurbs are fixed after module registration. Keep
// indices and prepared search strings per language. Enabled/available state is sampled live.
struct CategoryRows {
    std::vector<int> all[categoryCount], filtered[categoryCount];
    std::vector<std::string> searchText;
    size_t count = 0;
    int lang = -1;
    std::string query;
};

const CategoryRows& categoryRows() {
    static CategoryRows index;
    const auto& list = modules::all();
    const bool rebuild = index.count != list.size();
    const int lang = int(i18n::current());
    const bool langChanged = rebuild || index.lang != lang;
    if (rebuild) {
        for (auto& group : index.all) group.clear();
        for (int i = 0; i < int(list.size()); ++i) {
            for (int c = 0; c < categoryCount; ++c) {
                if (list[size_t(i)]->category() != categories[c]) continue;
                index.all[c].push_back(i);
                break;
            }
        }
        index.count = list.size();
    }
    if (langChanged) {
        index.searchText.resize(list.size());
        for (size_t i = 0; i < list.size(); ++i) index.searchText[i] = buildSearchText(list[i]);
        index.lang = lang;
    }
    if (langChanged || index.query != search) {
        index.query = search;
        const std::string lowerQuery = search[0] ? asciiLower(search) : std::string{};
        for (int c = 0; c < categoryCount; ++c) {
            index.filtered[c].clear();
            if (lowerQuery.empty()) continue;
            for (int i : index.all[c])
                if (matchesPrepared(index.searchText[size_t(i)], lowerQuery)) index.filtered[c].push_back(i);
        }
    }
    return index;
}

void cross(ImDrawList* d, ImVec2 c, float r, ImU32 col) {
    float w = std::round(1.5f * s());
    d->AddLine({c.x - r, c.y - r}, {c.x + r, c.y + r}, col, w);
    d->AddLine({c.x - r, c.y + r}, {c.x + r, c.y - r}, col, w);
}

// 7x7 pixel icons, drawn as plain squares so they stay as crisp as the game's own
constexpr const char* glyphs[][7] = {
    {".......", ".#####.", "##.#.##", "#######", ".#####.", "..###..", "...#..."}, // 0 Crystal
    {"..###..", "..#.#..", "..###..", "#######", "..###..", "..###..", ".##.##."}, // 1 Totem
    {".....##", "....##.", "...##..", ".#.##..", "..##...", ".#..#..", "#......"}, // 2 Combat (sword)
    {".......", "..###..", ".#...#.", "#..#..#", ".#...#.", "..###..", "......."}, // 3 Visual (eye)
    {"###.###", "#.#.#.#", "###.###", ".......", "#######", "#.....#", "#######"}, // 4 HUD (grid)
    {".#.#.#.", ".#####.", "##...##", ".#...#.", "##...##", ".#####.", ".#.#.#."}, // 5 Utility (gear)
    {"...#...", ".......", "..##...", "...#...", "...#...", "...#...", "..###.."}, // 6 Info
    {"...#...", "...#...", "..###..", "#######", "..###..", "...#...", "...#..."}, // 7 Look
    {".......", "......#", ".....#.", "#...#..", ".#.#...", "..#....", "......."}, // 8 Check
    {"..#####", "..#...#", "#####.#", "#...#.#", "#...###", "#...#..", "#####.."}, // 9 Profiles
    {"##...##", "#.....#", ".......", "..###..", ".......", "#.....#", "##...##"}, // 10 HUD editor
};
constexpr int infoGlyph = 6, lookGlyph = 7, checkGlyph = 8, profileGlyph = 9, hudGlyph = 10;

void glyph(ImDrawList* d, ImVec2 at, int index, ImU32 col) {
    float px = std::max(1.f, std::round(2.f * s()));
    for (int y = 0; y < 7; y++)
        for (int x = 0; x < 7; x++)
            if (glyphs[index][y][x] == '#') d->AddRectFilled({at.x + float(x) * px, at.y + float(y) * px}, {at.x + float(x + 1) * px, at.y + float(y + 1) * px}, col);
}

float glyphSize() { return 7.f * std::max(1.f, std::round(2.f * s())); }

// a small chevron pointing right, or down while folded open
void chevron(ImDrawList* d, ImVec2 c, float r, ImU32 col, float turn) {
    float a = turn * 1.5707964f, ca = std::cos(a), sa = std::sin(a), w = std::round(1.5f * s());
    auto at = [&](float x, float y) { return ImVec2{c.x + x * ca - y * sa, c.y + x * sa + y * ca}; };
    d->AddLine(at(-r * 0.5f, -r), at(r * 0.5f, 0.f), col, w);
    d->AddLine(at(r * 0.5f, 0.f), at(-r * 0.5f, r), col, w);
}

ImVec2 display() { return ImGui::GetIO().DisplaySize; }

// how much the backdrop darkens the world at a height of the display
float dimAt(float y) { return float(look.dim) / 100.f * (0.55f + 0.45f * std::clamp(y / std::max(1.f, display().y), 0.f, 1.f)); }

// the blurred game under a panel, darkened like the backdrop around it
void frosted(ImDrawList* d, ImVec2 a, ImVec2 b) {
    ImTextureID tex = look.frost ? frost::blurred() : ImTextureID(0);
    if (!tex) return;
    ImU32 top = rgba(mixRgb(white, black, dimAt(a.y)), 1.f), bottom = rgba(mixRgb(white, black, dimAt(b.y)), 1.f);
    d->PushTexture(tex);
    d->PrimReserve(6, 4);
    auto i = ImDrawIdx(d->_VtxCurrentIdx);
    for (int k : {0, 1, 2, 0, 2, 3}) d->PrimWriteIdx(ImDrawIdx(i + k));
    for (ImVec2 p : {a, ImVec2{b.x, a.y}}) d->PrimWriteVtx(p, frost::uv(p), top);
    for (ImVec2 p : {b, ImVec2{a.x, b.y}}) d->PrimWriteVtx(p, frost::uv(p), bottom);
    d->PopTexture();
}

// How much of the game a panel lets through: the Look page's choice, or less where the game behind is bright, so that
// light text keeps a dark ground. Eased, because the reading is a few frames old and comes a few times a second.
float clearOver(ImVec2 a, ImVec2 b, float clear) {
    constexpr float most = 0.2f, body = 0.07f;
    float want = clear;
    float behind = frost::brightness(a, b);
    if (behind >= 0.f) {
        behind *= 1.f - dimAt((a.y + b.y) * 0.5f);
        if (behind > most) want = std::min(clear, (most - body) / (behind - body));
    }
    float& eased = *ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID("clear"), want);
    eased += (want - eased) * std::min(1.f, ImGui::GetIO().DeltaTime * 8.f);
    return eased;
}

// Panels and the window: a body the game shows through, a black edge and a hard shadow to the right and below. The
// shadow stays outside the body, or it would show through the glass.
void box(ImDrawList* d, ImVec2 a, ImVec2 b, float clear) {
    float sh = std::max(2.f, std::round(3.f * s()));
    d->PushClipRectFullScreen();
    d->AddRectFilled({b.x + 1.f, a.y + sh}, {b.x + 1.f + sh, b.y + 1.f + sh}, rgba(black, 0.34f));
    d->AddRectFilled({a.x + sh, b.y + 1.f}, {b.x + 1.f, b.y + 1.f + sh}, rgba(black, 0.34f));
    if (clear > 0.f) frosted(d, a, b);
    d->AddRectFilled(a, b, rgba(ground, 1.f - clear));
    d->AddRect({a.x - 1.f, a.y - 1.f}, {b.x + 1.f, b.y + 1.f}, rgba(outline, 1.f));
    d->PopClipRect();
}

// Glass under a header: a light rim on the lit sides and the short diagonal streaks of the game's glass texture, one in
// the top left and one in the bottom right corner.
void shine(ImDrawList* d, ImVec2 a, ImVec2 b, float clear) {
    if (clear <= 0.f || b.y - a.y < 12.f * s()) return;
    float px = std::max(1.f, std::round(2.f * s()));
    ImU32 rim = rgba(white, 0.14f * clear), streak = rgba(white, 0.16f * clear);
    d->AddRectFilled(a, {b.x, a.y + 1.f}, rim);
    d->AddRectFilled({a.x, a.y + 1.f}, {a.x + 1.f, b.y}, rim);
    auto stair = [&](ImVec2 from, int steps) {
        for (int k = 0; k < steps; k++) d->AddRectFilled({from.x + float(k) * px, from.y - float(k) * px}, {from.x + float(k + 1) * px, from.y - float(k - 1) * px}, streak);
    };
    stair({a.x + 3.f * px, a.y + 5.f * px}, 3);
    stair({a.x + 3.f * px, a.y + 8.f * px}, 2);
    stair({b.x - 6.f * px, b.y - 3.f * px}, 3);
}

// the header on top of a panel, shaded like a block face: a lighter top row and a darker bottom row
void headerBar(ImDrawList* d, ImVec2 a, ImVec2 b, unsigned col) {
    float solid = 1.f - clearness() * 0.3f;
    d->AddRectFilled(a, b, rgba(col, solid));
    d->AddRectFilled(a, {b.x, a.y + 1.f}, rgba(mixRgb(col, tint, 0.8f), 0.7f));
    d->AddRectFilled({a.x, b.y - 1.f}, b, rgba(mixRgb(col, black, 0.33f), solid));
}

// a square close button; true when pressed
bool closeButton(const char* id, ImVec2 a, float size, ImU32 ink, ImU32 hoverFill) {
    ImGui::SetCursorScreenPos(a);
    bool pressed = ImGui::InvisibleButton(id, {size, size});
    float hot = fadeTo(ImGui::GetItemID(), ImGui::IsItemHovered());
    ImDrawList* d = ImGui::GetWindowDrawList();
    if (hot > 0.f) d->AddRectFilled(a, {a.x + size, a.y + size}, mix(hoverFill & ~IM_COL32_A_MASK, hoverFill, hot));
    cross(d, {std::floor(a.x + size * 0.5f), std::floor(a.y + size * 0.5f)}, std::round(3.5f * s()), ink);
    return pressed;
}

}

// A card like the ones in the lower right corner: solid, a black edge, a hard shadow and the accent down its left side,
// beside the mouse and inside the display, above everything else.
// a colour's name in that colour, lifted towards white where it would sink into the dark card
static ImU32 readable(unsigned rgb) {
    float c[3] = {float((rgb >> 16) & 0xFF) / 255.f, float((rgb >> 8) & 0xFF) / 255.f, float(rgb & 0xFF) / 255.f};
    float luma = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
    float lift = luma < 0.45f ? (0.45f - luma) / (1.f - luma) : 0.f;
    for (float& v : c) v += (1.f - v) * lift;
    return IM_COL32(int(c[0] * 255.f + 0.5f), int(c[1] * 255.f + 0.5f), int(c[2] * 255.f + 0.5f), 255);
}

static void card(const char* t, ImU32 edge, ImU32 ink) {
    if (!t || !*t) return;
    float sc = s(), size = std::round(body * sc), lineH = std::round(size * leading), wrap = std::round(260.f * sc);
    float padX = std::round(9.f * sc), padY = std::round(5.f * sc), mark = std::max(2.f, std::round(2.f * sc));
    const char* end = t + std::strlen(t);
    std::vector<std::pair<const char*, const char*>> lines;
    float width = 0.f;
    for (const char* at = t; at < end;) {
        const char* cut = fontRegular->CalcWordWrapPosition(size, at, end, wrap);
        if (cut == at) cut = at + 1;
        const char* stop = cut;
        while (stop > at && stop[-1] == ' ') --stop;
        lines.emplace_back(at, stop);
        width = std::max(width, fontRegular->CalcTextSizeA(size, FLT_MAX, 0.f, at, stop).x);
        while (cut < end && (*cut == ' ' || *cut == '\n')) ++cut;
        at = cut;
    }
    ImVec2 box{std::ceil(width) + padX * 2.f + mark, float(lines.size()) * lineH + padY * 2.f};
    ImVec2 m = ImGui::GetMousePos(), view = display();
    float gap = std::round(14.f * sc);
    ImVec2 p{m.x + gap, m.y + gap};
    if (p.x + box.x + 4.f > view.x) p.x = m.x - gap - box.x;
    if (p.y + box.y + 4.f > view.y) p.y = m.y - gap - box.y;
    p = snap({std::max(1.f, p.x), std::max(1.f, p.y)});
    ImVec2 q = p + box;
    ImDrawList* d = ImGui::GetForegroundDrawList();
    float drop = std::round(3.f * sc);
    d->AddRectFilled({p.x + drop, p.y + drop}, {q.x + drop, q.y + drop}, rgba(black, 0.5f));
    d->AddRectFilled(p, q, rgba(ground, 1.f));
    d->AddRect({p.x - 1.f, p.y - 1.f}, {q.x + 1.f, q.y + 1.f}, rgba(outline, 1.f));
    d->AddRectFilled(p, {p.x + mark, q.y}, edge);
    float y = p.y + padY;
    for (auto [a, b] : lines) {
        words(d, fontRegular, size, {p.x + mark + padX, std::round(y + (lineH - size) * 0.5f)}, ink, a, b);
        y += lineH;
    }
}

void tip(const char* t) { card(t, accent(1.f), text(0.92f)); }

void tip(const char* t, unsigned tint) {
    ImU32 c = readable(tint);
    card(t, c, c);
}

void tooltip(const char* t) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_NoSharedDelay)) tip(t ? i18n::tr(t) : t);
}

namespace {

// Where a panel sits, as a share of the display so a new resolution keeps the layout. Until it is dragged it follows
// the default row, which centres itself on any display.
struct Spot {
    ImVec2 at{0.f, 0.f};
    ImVec2 grab{0.f, 0.f};
    bool placed = false;
    bool open = true;
    // where it was drawn last, for the others to snap to
    ImVec2 seenAt{0.f, 0.f}, seenSize{0.f, 0.f};
    int seenFrame = -1;
};

// the Facet panel, one panel per category, then the window
constexpr int panelCount = categoryCount + 1, windowSpot = panelCount;
constexpr const char* spotKeys[] = {"Facet", "Crystal", "Totem", "Combat", "Visual", "HUD", "Utility", "Window"};
constexpr const char* panelIds[] = {"##facet_Facet", "##facet_Crystal", "##facet_Totem", "##facet_Combat",
                                    "##facet_Visual", "##facet_HUD", "##facet_Utility"};
Spot spots[panelCount + 1];
bool spotsRead = false;

// where each module row was drawn, for the tour
struct Rect {
    ImVec2 a, b;
};
struct Row {
    Rect at;
    int frame = -1;
};
std::vector<Row> rowsDrawn;

constexpr float panelW = 176.f, panelGap = 10.f, panelTop = 58.f, headH = 30.f, rowH = 26.f, bodyPad = 4.f;
constexpr float windowW = 500.f, windowH = 580.f;
int panelRows(float sc) {
    int fit = std::max(1, int((display().x / sc - 16.f + panelGap) / (panelW + panelGap)));
    return (panelCount + fit - 1) / fit;
}

// Use the same rounded pixels for placement, clipping and scrolling.
float categoryBody(float sc, int count) {
    float gap = std::round(bodyPad * sc), row = std::round(rowH * sc);
    int bands = panelRows(sc);
    float budget = (display().y - (panelTop + 16.f + (bands - 1) * 2.f * panelGap) * sc) / bands;
    int visible = std::max(1, int((budget - std::round(headH * sc) - 2.f * gap) / row));
    return 2.f * gap + row * float(std::min(count, visible));
}

void writeSpot(int i) {
    auto& j = layout()[spotKeys[i]];
    j = nlohmann::json::object();
    if (spots[i].placed) {
        j["x"] = spots[i].at.x;
        j["y"] = spots[i].at.y;
    }
    if (!spots[i].open) j["open"] = false;
    config::touch();
}

void resetSpots() {
    for (int i = 0; i <= panelCount; i++) {
        spots[i] = {};
        writeSpot(i);
    }
}

// the height a panel takes in the default rows, unscaled: its header and its list up to where the list scrolls
float panelHeight(int i, float sc) {
    if (i == 0) return headH + 26.f + 12.f + rowH * 5.f + bodyPad;
    const int n = int(categoryRows().all[i - 1].size());
    return (std::round(headH * sc) + categoryBody(sc, n)) / sc;
}

// The default layout: the Facet panel and the categories in as few centred rows as fit the display, evened out (seven
// panels that need two rows go four and three), each row below the tallest panel of the one above. Returns the top
// left of panel i and, through bottom, where the lowest row ends.
ImVec2 rowSpot(int i, float* bottom = nullptr) {
    float sc = s();
    ImVec2 view = display();
    int rows = panelRows(sc);
    int perRow = (panelCount + rows - 1) / rows;
    float y = panelTop;
    ImVec2 out{0.f, 0.f};
    for (int r = 0, first = 0; first < panelCount; r++, first += perRow) {
        int count = std::min(perRow, panelCount - first);
        float width = float(count) * panelW + float(count - 1) * panelGap, tallest = 0.f;
        for (int k = 0; k < count; k++) {
            tallest = std::max(tallest, panelHeight(first + k, sc));
            if (first + k == i) out = {std::floor((view.x - width * sc) * 0.5f + float(k) * (panelW + panelGap) * sc), std::floor(y * sc)};
        }
        y += tallest + panelGap * 2.f;
    }
    if (bottom) *bottom = y * sc;
    return out;
}

ImVec2 defaultSpot(int i, ImVec2 size) {
    if (i != windowSpot) return rowSpot(i);
    float sc = s(), bottom = 0.f;
    ImVec2 view = display();
    rowSpot(0, &bottom);
    // in a small game window the panels leave no room below them, so the window covers their last rows instead
    const float least = 300.f * sc, hints = (look.hints ? 56.f : 16.f) * sc;
    return {(view.x - size.x) * 0.5f, std::max(0.f, std::min(bottom + 4.f * sc, view.y - least - hints))};
}

// 2: six categories (0.3.13-module12). Spots saved under an older edition were placed around other panels, and the
// new categories would land on them, so they go back to the default rows once.
constexpr int layoutEdition = 2;

// true when a panel's header lies under another panel, so one of them can't be seen or grabbed
bool headersHidden() {
    float sc = s();
    ImVec2 view = display();
    if (view.x < 1.f || view.y < 1.f) return false;
    ImVec2 a[panelCount], b[panelCount];
    for (int i = 0; i < panelCount; i++) {
        a[i] = spots[i].placed ? ImVec2{spots[i].at.x * view.x, spots[i].at.y * view.y} : rowSpot(i);
        float h = spots[i].open ? panelHeight(i, sc) : headH;
        b[i] = a[i] + ImVec2{panelW * sc, h * sc};
    }
    float slack = 2.f * sc;
    for (int i = 0; i < panelCount; i++)
        for (int j = 0; j < panelCount; j++) {
            if (i == j) continue;
            float headBottom = a[i].y + headH * sc;
            bool across = a[i].x + slack < b[j].x && b[i].x - slack > a[j].x;
            bool down = a[i].y + slack < b[j].y && headBottom - slack > a[j].y;
            if (across && down) return true;
        }
    return false;
}

void dropPanelSpots() {
    for (int i = 0; i < panelCount; i++) {
        spots[i].placed = false;
        writeSpot(i);
    }
}

void readSpots() {
    if (std::exchange(spotsRead, true)) return;
    auto& menu = layout();
    for (int i = 0; i <= panelCount; i++) {
        const auto& j = menu.contains(spotKeys[i]) ? menu[spotKeys[i]] : nlohmann::json();
        float x = config::read(j, "x", -1.f), y = config::read(j, "y", -1.f);
        spots[i].placed = x >= 0.f && x <= 1.f && y >= 0.f && y <= 1.f;
        if (spots[i].placed) spots[i].at = {x, y};
        spots[i].open = config::read(j, "open", true);
    }
    if (config::read(menu, "layout", 0) < layoutEdition) {
        bool any = false;
        for (int i = 0; i < panelCount; i++) any |= spots[i].placed;
        if (any) logger::info("menu: panel spots from an older layout, back to the default rows");
        dropPanelSpots();
        menu["layout"] = layoutEdition;
        config::touch();
    } else if (headersHidden()) {
        logger::info("menu: a panel lay under another one, back to the default rows");
        dropPanelSpots();
    }
}

// the top left corner in pixels, kept on the display with the whole header in reach
ImVec2 place(int i, ImVec2 size) {
    ImVec2 view = display();
    Spot& spot = spots[i];
    ImVec2 p = spot.placed ? ImVec2{spot.at.x * view.x, spot.at.y * view.y} : defaultSpot(i, size);
    p.x = std::clamp(p.x, 0.f, std::max(0.f, view.x - size.x));
    p.y = std::clamp(p.y, 0.f, std::max(0.f, view.y - (i == windowSpot ? headH * s() : size.y)));
    p = snap(p);
    spot.seenAt = p;
    spot.seenSize = size;
    spot.seenFrame = ImGui::GetFrameCount();
    return p;
}

// While dragged, a panel's edges catch on the display's edges and on the edges of the panels next to it, within 8 px:
// side by side with the usual gap, or lined up. The window catches only on the display's edges: it is wide and passes
// many panel edges on its way, and catching on each of them made it stick and jump instead of following the mouse.
ImVec2 snapTo(int i, ImVec2 to, ImVec2 size) {
    float reach = 8.f * s(), gap = std::round(panelGap * s());
    ImVec2 view = display(), out = to;
    float nearX = reach, nearY = reach;
    auto tryX = [&](float x) {
        float off = std::fabs(x - to.x);
        if (off >= nearX) return;
        nearX = off;
        out.x = x;
    };
    auto tryY = [&](float y) {
        float off = std::fabs(y - to.y);
        if (off >= nearY) return;
        nearY = off;
        out.y = y;
    };
    tryX(0.f);
    tryX(view.x - size.x);
    tryY(0.f);
    tryY(view.y - size.y);
    if (i == windowSpot) return out;
    int frame = ImGui::GetFrameCount();
    for (int j = 0; j <= panelCount; j++) {
        const Spot& o = spots[j];
        if (j == i || o.seenFrame < frame - 1) continue;
        ImVec2 a = o.seenAt, b = o.seenAt + o.seenSize;
        bool rowsMeet = to.y < b.y + reach && to.y + size.y > a.y - reach;
        bool columnsMeet = to.x < b.x + reach && to.x + size.x > a.x - reach;
        if (rowsMeet) {
            tryX(b.x + gap);
            tryX(a.x - gap - size.x);
            tryY(a.y);
        }
        if (columnsMeet) {
            tryY(b.y + gap);
            tryY(a.y - gap - size.y);
            tryX(a.x);
            tryX(b.x - size.x);
        }
    }
    return out;
}

// The panel being dragged. It moves at the start of the menu's frame, before anything is drawn, so it sits under the
// mouse in the same frame the mouse moved; letting go, or the game losing focus, ends the drag and keeps the spot.
int dragged = -1;

void followDrag() {
    if (dragged < 0) return;
    Spot& spot = spots[dragged];
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (spot.placed) writeSpot(dragged);
        dragged = -1;
        return;
    }
    ImVec2 moved = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.f);
    if (moved.x == 0.f && moved.y == 0.f) return;
    ImVec2 view = display(), panel = spot.seenSize;
    ImVec2 to{spot.grab.x * view.x + moved.x, spot.grab.y * view.y + moved.y};
    if (look.snap) to = snapTo(dragged, to, panel);
    to.x = std::clamp(to.x, 0.f, std::max(0.f, view.x - panel.x));
    to.y = std::clamp(to.y, 0.f, std::max(0.f, view.y - headH * s()));
    spot.at = {to.x / view.x, to.y / view.y};
    spot.placed = true;
}

// the header strip picks its panel up; a right click on it folds the panel
void dragBar(int i, ImVec2 a, ImVec2 size, ImVec2 panel) {
    ImGui::SetCursorScreenPos(a);
    ImGui::InvisibleButton("bar", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    if (ImGui::IsItemActivated() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        ImVec2 view = display(), at = place(i, panel);
        spots[i].grab = {at.x / view.x, at.y / view.y};
        dragged = i;
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        spots[i].open = !spots[i].open;
        writeSpot(i);
    }
}

constexpr ImGuiWindowFlags panelFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav;

bool beginPanel(const char* id, ImVec2 at, ImVec2 size) {
    ImGui::SetNextWindowPos(at, ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    return ImGui::Begin(id, nullptr, panelFlags);
}

void openWindow(int page) {
    if (page == selected) return;
    selected = page;
    windowIn = windowTall = 0.f;
    if (page != nothing) ImGui::SetWindowFocus("##facet_window");
}

// A few accent pixels fly off a row or switch when its module turns on, drawn above the panels.
sparks::Pool flying;

void burst(ImVec2 a, ImVec2 b) {
    if (shared.motion) flying.burst(a, b, s());
}

void drawSparks() { flying.draw(ImGui::GetForegroundDrawList(), mixRgb(tint, white, 0.4f), s()); }

// One module: a left click switches it, a right click or the chevron opens its window. While on, the row fills from the
// left and an accent edge grows up its side.
void moduleRow(Module* m, int index, ImVec2 a, float w) {
    float sc = s(), h = std::round(rowH * sc), more = std::round(24.f * sc);
    ImDrawList* d = ImGui::GetWindowDrawList();
    bool live = usable(m), shown = selected == index;
    if (rowsDrawn.size() <= size_t(index)) rowsDrawn.resize(size_t(index) + 1);
    rowsDrawn[size_t(index)] = {{a, {a.x + w, a.y + h}}, ImGui::GetFrameCount()};
    ImGui::PushID(index);
    ImGui::SetCursorScreenPos(a);
    bool pressed = ImGui::InvisibleButton("row", {w - more, h}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    bool right = pressed && ImGui::IsMouseReleased(ImGuiMouseButton_Right);
    bool hovered = ImGui::IsItemHovered();
    tooltip(live ? i18n::tr(m->blurb().c_str()) : i18n::tr("Not available on this Minecraft version."));
    ImGui::SetCursorScreenPos({a.x + w - more, a.y});
    bool chevronPressed = ImGui::InvisibleButton("more", {more, h});
    bool chevronHot = ImGui::IsItemHovered();
    if (pressed && !right && live) {
        m->setEnabled(!m->enabled());
        if (m->enabled()) burst(a, {a.x + w - more, a.y + h});
    }
    if (right || chevronPressed || (pressed && !live)) openWindow(shown ? nothing : index);

    float hot = fadeTo(ImGui::GetID("hot"), hovered || chevronHot);
    float on = fadeTo(ImGui::GetID("on"), m->enabled() && live, 0.16f);
    float fill = std::max(on, hot);
    if (fill > 0.f) d->AddRectFilled(a, {a.x + w * fill, a.y + h}, mix(rgba(white, 0.05f), accent(0.16f), on));
    if (on > 0.f) d->AddRectFilled({a.x, a.y + h * (1.f - on)}, {a.x + std::round(2.f * sc), a.y + h}, accent(1.f));

    float size = 14.5f * sc;
    ImU32 ink = !live ? rgba(dim, 1.f) : mix(mix(rgba(off, 1.f), text(1.f), hot * 0.6f), text(1.f), on);
    textFit(d, on > 0.5f ? fontBold : fontRegular, size, snap({a.x + 12.f * sc, a.y + (h - size) * 0.5f - 1.f * sc}), ink, m->title(), w - more - 16.f * sc);
    ImVec2 c = snap({a.x + w - more * 0.5f, a.y + h * 0.5f});
    if (!live && !chevronHot && !shown) {
        const char* na = i18n::tr("n/a");
        ImVec2 t = measure(fontMono, 11.f * sc, na);
        textAt(d, fontMono, 11.f * sc, snap({a.x + w - 10.f * sc - t.x, c.y - t.y * 0.5f}), rgba(dim, 1.f), na);
    } else if (shown || hot > 0.f) {
        ImU32 col = shown ? accent(1.f) : chevronHot ? text(1.f) : rgba(dim, 0.55f + 0.45f * hot);
        chevron(d, c, std::round(3.5f * sc), col, 0.f);
    }
    ImGui::PopID();
}

// Only materialize the live subset when a state filter is selected.
const std::vector<int>& visibleRows(int c, const std::vector<int>& source) {
    if (!moduleFilter) return source;
    static std::vector<int> groups[categoryCount];
    auto& rows = groups[c];
    rows.clear();
    if (rows.capacity() < source.size()) rows.reserve(source.size());
    for (int i : source) {
        auto* m = modules::all()[size_t(i)];
        if ((moduleFilter == 1 && m->enabled() && usable(m)) ||
            (moduleFilter == 2 && !m->enabled() && usable(m)) ||
            (moduleFilter == 3 && !usable(m))) rows.push_back(i);
    }
    return rows;
}

// a category panel: the header with its icon, name and how many are on, then its scrollable module list
void categoryPanel(int c, float rise) {
    float sc = s();
    auto& list = modules::all();
    const auto& index = categoryRows();
    const auto& rows = visibleRows(c, search[0] ? index.filtered[c] : index.all[c]);
    int spot = c + 1;
    float w = std::round(panelW * sc), hh = std::round(headH * sc), rh = std::round(rowH * sc), pad = std::round(bodyPad * sc);
    ImGuiID foldId = ImGui::GetID(spotKeys[spot]);
    float open = fadeTo(foldId, spots[spot].open && !rows.empty(), 0.14f);
    float fullBodyH = float(rows.size()) * rh + pad * 2.f;
    float maxBodyH = categoryBody(sc, int(rows.size()));
    float bodyH = std::round(std::min(fullBodyH, maxBodyH) * open);
    bool scrollable = fullBodyH > maxBodyH + 1.f;
    ImVec2 size{w, hh + bodyH};
    ImVec2 at = place(spot, size);
    at.y += rise;
    if (beginPanel(panelIds[spot], at, size)) {
        ImDrawList* d = ImGui::GetWindowDrawList();
        float clear = clearOver(at, at + size, clearness());
        box(d, at, at + size, clear);
        shine(d, {at.x, at.y + hh}, at + size, clear);
        headerBar(d, at, {at.x + w, at.y + hh}, headerOf(spot));
        float more = std::round(26.f * sc);
        dragBar(spot, at, {w - more, hh}, size);
        ImGui::SetCursorScreenPos({at.x + w - more, at.y});
        if (ImGui::InvisibleButton("fold", {more, hh})) {
            spots[spot].open = !spots[spot].open;
            writeSpot(spot);
        }
        float gs = glyphSize(), mid = at.y + std::floor(hh * 0.5f);
        ImU32 label = rgba(white, rows.empty() ? 0.55f : 1.f);
        glyph(d, snap({at.x + 10.f * sc, mid - gs * 0.5f}), c, label);
        float ts = 14.5f * sc;
        textAt(d, fontBold, ts, snap({at.x + 10.f * sc + gs + 8.f * sc, mid - ts * 0.62f}), label, i18n::tr(categories[c]));
        char count[16];
        if (moduleFilter || search[0]) {
            std::snprintf(count, sizeof(count), "%d/%d", int(rows.size()), int(index.all[c].size()));
        } else {
            int on = 0;
            for (int i : rows) on += list[size_t(i)]->enabled() && usable(list[size_t(i)]);
            std::snprintf(count, sizeof(count), "%d/%d", on, int(rows.size()));
        }
        ImVec2 ct = measure(fontMono, 11.f * sc, count);
        textAt(d, fontMono, 11.f * sc, snap({at.x + w - more - ct.x, mid - ct.y * 0.5f}), rgba(white, 0.75f), count);
        chevron(d, snap({at.x + w - more * 0.5f, mid}), std::round(3.5f * sc), rgba(white, 0.9f), open);
        if (bodyH > 0.f) {
            if (scrollable) {
                ImGui::SetCursorScreenPos({at.x, at.y + hh});
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.f, 0.f});
                ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, std::max(3.f, std::round(4.f * sc)));
                if (ImGui::BeginChild("rows", {w, bodyH}, 0, ImGuiWindowFlags_NoBackground)) {
                    float y = ImGui::GetCursorScreenPos().y + pad;
                    float rowW = w - (ImGui::GetScrollMaxY() > 0.f ? std::round(5.f * sc) : 0.f);
                    for (int i : rows) {
                        moduleRow(list[size_t(i)], i, snap({at.x, y}), rowW);
                        y += rh;
                    }
                    ImGui::SetCursorScreenPos({at.x, y + pad});
                    ImGui::Dummy({1.f, 0.f});
                }
                ImGui::EndChild();
                ImGui::PopStyleVar(2);
            } else {
                d->PushClipRect({at.x, at.y + hh}, at + size, true);
                float y = at.y + hh + pad;
                for (int i : rows) {
                    moduleRow(list[size_t(i)], i, snap({at.x, y}), w);
                    y += rh;
                }
                d->PopClipRect();
            }
        }
    }
    ImGui::End();
}

// a text field like the game's: dark, square, its edge taking the accent while typing; `lens` puts a magnifier in front
bool textField(const char* id, const char* hintText, char* buf, size_t size, ImVec2 a, float width, bool lens,
               ImGuiInputTextCallback filter = nullptr) {
    float sc = s(), h = std::round(26.f * sc), gs = lens ? glyphSize() : 0.f, inset = lens ? gs + 12.f * sc : 8.f * sc;
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImGui::PushID(id);
    ImGuiID line = ImGui::GetID("##line");
    float was = ImGui::GetStateStorage()->GetFloat(line, 0.f);
    d->AddRectFilled(a, {a.x + width, a.y + h}, rgba(black, 0.3f));
    d->AddRect(a, {a.x + width, a.y + h}, mix(rgba(edge, 1.f), accent(0.9f), was));
    ImGui::SetCursorScreenPos({a.x + inset, a.y});
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {0.f, (h - 14.f * sc) * 0.5f});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.f);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, vec4(dim));
    ImVec4 picked = vec4(tint);
    picked.w = 0.3f;
    ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, picked);
    ImGui::PushFont(fontRegular, 14.f * sc);
    ImGui::SetNextItemWidth(width - inset - 6.f * sc);
    bool entered = ImGui::InputTextWithHint("##text", i18n::tr(hintText), buf, size,
                                            ImGuiInputTextFlags_EnterReturnsTrue | (filter ? ImGuiInputTextFlags_CallbackCharFilter : 0), filter);
    bool focused = ImGui::IsItemActive();
    ImGui::PopFont();
    ImGui::PopStyleColor(5);
    ImGui::PopStyleVar(2);
    fadeTo(line, focused, 0.14f);
    ImGui::PopID();
    if (!lens) return entered;
    float px = std::max(1.f, std::round(2.f * sc));
    // a magnifier from the same pixels as the icons
    constexpr const char* glass[] = {".###...", "#...#..", "#...#..", "#...#..", ".####..", "....##.", ".....##"};
    ImVec2 g = snap({a.x + 8.f * sc, a.y + (h - gs) * 0.5f});
    for (int y = 0; y < 7; y++)
        for (int x = 0; x < 7; x++)
            if (glass[y][x] == '#') d->AddRectFilled({g.x + float(x) * px, g.y + float(y) * px}, {g.x + float(x + 1) * px, g.y + float(y + 1) * px}, rgba(dim, 1.f));
    return entered;
}

void searchBox(ImVec2 a, float width) {
    const bool clear = search[0] || moduleFilter;
    float h = std::round(26.f * s());
    textField("search", "Search modules \u2026", search, sizeof(search), a, width - (clear ? h : 0.f), true);
    if (clear) {
        if (closeButton("clear-search", {a.x + width - h, a.y}, h, text(0.85f), accent(0.25f))) clearSearch();
        tooltip("Clear search and filters");
    }
}

// a row of the Facet panel that opens one of Facet's own pages or the HUD editor; true when clicked
bool pageRow(const char* id, bool shown, int icon, const char* label, ImVec2 r, float w, float h) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(r);
    bool pressed = ImGui::InvisibleButton(id, {w, h}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    float hot = fadeTo(ImGui::GetItemID(), ImGui::IsItemHovered());
    if (hot > 0.f) d->AddRectFilled(r, {r.x + w * hot, r.y + h}, rgba(white, 0.05f));
    float gs = glyphSize(), size = 14.5f * sc;
    glyph(d, snap({r.x + 12.f * sc, r.y + (h - gs) * 0.5f}), icon, shown ? accent(1.f) : rgba(off, 1.f));
    textAt(d, fontRegular, size, snap({r.x + 12.f * sc + gs + 8.f * sc, r.y + (h - size) * 0.5f - 1.f * sc}),
           mix(rgba(off, 1.f), text(1.f), std::max(hot * 0.6f, shown ? 1.f : 0.f)), i18n::tr(label));
    if (shown || hot > 0.f)
        chevron(d, snap({r.x + w - 12.f * sc, r.y + h * 0.5f}), std::round(3.5f * sc), shown ? accent(1.f) : rgba(dim, 0.55f + 0.45f * hot), 0.f);
    return pressed;
}

void togglePage(int page) { openWindow(selected == page ? nothing : page); }

// the first panel: the wordmark, a close button, search, Info & Key, Look, Profiles and the HUD editor
void facetPanel(float rise) {
    float sc = s();
    float w = std::round(panelW * sc), hh = std::round(headH * sc), rh = std::round(rowH * sc), pad = std::round(bodyPad * sc);
    float searchH = std::round(26.f * sc), inset = std::round(6.f * sc);
    float open = fadeTo(ImGui::GetID(spotKeys[0]), spots[0].open, 0.14f);
    float bodyH = std::round((searchH + inset * 2.f + rh * 5.f + pad) * open);
    ImVec2 size{w, hh + bodyH};
    ImVec2 at = place(0, size);
    at.y += rise;
    if (beginPanel(panelIds[0], at, size)) {
        ImDrawList* d = ImGui::GetWindowDrawList();
        float clear = clearOver(at, at + size, clearness());
        box(d, at, at + size, clear);
        shine(d, {at.x, at.y + hh}, at + size, clear);
        d->AddRectFilled(at, {at.x + w, at.y + hh}, rgba(headDark, 1.f - clear * 0.3f));
        d->AddRectFilled({at.x, at.y + hh - 1.f}, {at.x + w, at.y + hh}, rgba(headerOf(0), 1.f));
        float more = std::round(26.f * sc);
        dragBar(0, at, {w - more, hh}, size);
        if (closeButton("close", {at.x + w - more, at.y}, more - 1.f, text(0.85f), rgba(header, 1.f))) ui::toggleMenu(false);
        float lh = std::round(12.f * sc), mid = at.y + std::floor(hh * 0.5f);
        logo::draw(d, snap({at.x + 11.f * sc, mid - lh * 0.5f - 1.f * sc}), lh, ImGui::GetStyle().Alpha, false);
        textAt(d, fontMono, 10.5f * sc, snap({at.x + 11.f * sc + logo::width(lh) + 8.f * sc, mid - 7.f * sc}), rgba(dim, 1.f), "v" FACET_VERSION);
        if (bodyH > 0.f) {
            d->PushClipRect({at.x, at.y + hh}, at + size, true);
            searchBox(snap({at.x + inset, at.y + hh + inset}), w - inset * 2.f);
            ImVec2 r = snap({at.x, at.y + hh + inset * 2.f + searchH});
            constexpr const char* filters[] = {"All", "On", "Off", "N/A"};
            const float cell = (w - inset * 2.f) / 4.f;
            for (int i = 0; i < 4; ++i) {
                ImVec2 a = snap({r.x + inset + cell * i, r.y});
                ImVec2 b = snap({r.x + inset + cell * (i + 1) - sc, r.y + rh - 4.f * sc});
                ImGui::SetCursorScreenPos(a);
                ImGui::PushID(i);
                if (ImGui::InvisibleButton("filter", b - a)) moduleFilter = i;
                const bool picked = i == moduleFilter;
                d->AddRectFilled(a, b, picked ? accent(1.f) : rgba(black, ImGui::IsItemHovered() ? 0.55f : 0.25f));
                auto label = i18n::tr(filters[i]);
                float fs = 12.f * sc;
                textAt(d, fontRegular, fs, snap((a + b - measure(fontRegular, fs, label)) * 0.5f),
                       rgba(picked ? black : white, 1.f), label);
                if (i == 3) tooltip("Unavailable modules");
                ImGui::PopID();
            }
            r.y += rh;
            if (pageRow("info", selected == infoPanel, infoGlyph, "Info & Key", r, w, rh)) togglePage(infoPanel);
            if (pageRow("look", selected == lookPanel, lookGlyph, "Look", {r.x, r.y + rh}, w, rh)) togglePage(lookPanel);
            if (pageRow("profiles", selected == profilesPanel, profileGlyph, "Profiles", {r.x, r.y + rh * 2.f}, w, rh)) togglePage(profilesPanel);
            if (pageRow("hud", false, hudGlyph, "HUD editor", {r.x, r.y + rh * 3.f}, w, rh)) hud::edit(true);
            d->PopClipRect();
        }
    }
    ImGui::End();
}

// Reset sits at the row's right end: the first click arms it for 3 s, the second resets, and Undo brings the old
// values back until another module's page opens.
void resetButton(Module* m) {
    static Module* armedFor = nullptr;
    static Module* undoFor = nullptr;
    static double until = 0.;
    if (undoFor && undoFor != m) {
        undoFor->dropUndo();
        undoFor = nullptr;
    }
    const bool undo = undoFor == m && m->canUndoReset();
    const bool armed = armedFor == m && ImGui::GetTime() < until;
    const char* label = undo ? "Undo reset" : armed ? "Reset everything?" : "Reset all";
    ImGui::SameLine();
    float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x - buttonSize(i18n::tr(label)).x;
    ImGui::SetCursorScreenPos({std::max(right, ImGui::GetCursorScreenPos().x), ImGui::GetCursorScreenPos().y});
    if (button(label)) {
        if (undo) {
            m->undoReset();
            undoFor = nullptr;
        } else if (armed) {
            m->resetSettings();
            undoFor = m;
            armedFor = nullptr;
        } else {
            armedFor = m;
            until = ImGui::GetTime() + 3.;
        }
    }
    tooltip(undo ? "Brings back the settings from before the reset." : "Puts every setting of this module back to its default. Its switch and toggle key stay.");
}

void modulePage(Module* m) {
    bind::row(m);
    if (!m->warning().empty()) {
        warning(m->warning().c_str());
        ImGui::Spacing();
    }
    if (!usable(m)) {
        if (m->yields()) paragraph(m->yieldNote(), amber(1.f), note * s());
        else paragraph(i18n::tr("A signature is missing on this Minecraft version, so the module is off. A Facet update brings it back."), bad(1.f),
                       note * s());
        return;
    }
    if (m->hasSettings()) {
        static Module* confirm = nullptr;
        static double until = 0.;
        const bool stored = m->hasBookmark();
        const bool armed = confirm == m && ImGui::GetTime() < until;
        if (button(armed ? "Replace saved values?" : "Remember values")) {
            if (!stored || armed) {
                m->remember();
                confirm = nullptr;
            } else {
                confirm = m;
                until = ImGui::GetTime() + 3.;
            }
        }
        tooltip("Saves settings for this module only. Its switch and toggle key stay unchanged.");
        if (stored) {
            ImGui::SameLine();
            if (button("Restore values")) {
                confirm = nullptr;
                m->swapRemembered();
            }
            tooltip("Swaps current and saved settings. Press again to undo.");
        }
        resetButton(m);
        ImGui::Spacing();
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

constexpr float chipGap = 4.f;

ImVec2 chipSize(const char* label) {
    float sc = s();
    ImVec2 t = measure(fontRegular, note * sc, label);
    return {std::round(t.x + 24.f * sc), std::round(t.y + 12.f * sc)};
}

}

void rowLabel(const char* label, float height) {
    float size = body * s();
    ImVec2 p = ImGui::GetCursorScreenPos();
    textAt(ImGui::GetWindowDrawList(), fontRegular, size, snap({p.x, p.y + (height - size) * 0.5f}), text(0.92f), i18n::tr(label));
}

namespace {

// a button like the game's own: a raised face with a light top and a dark bottom row
void blockButton(ImVec2 p, ImVec2 box, const char* shown, bool hovered, bool held) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float h = fadeTo(ImGui::GetItemID(), hovered);
    ImVec2 q = p + box;
    d->AddRectFilled(p, q, held ? rgba(chipHeld, 1.f) : mix(rgba(chip, 1.f), rgba(chipHover, 1.f), h));
    if (!held) {
        d->AddRectFilled(p, {q.x, p.y + 1.f}, rgba(white, 0.09f + 0.05f * h));
        d->AddRectFilled({p.x, q.y - 2.f}, q, rgba(black, 0.35f));
    }
    d->AddRect({p.x - 1.f, p.y - 1.f}, {q.x + 1.f, q.y + 1.f}, mix(rgba(outline, 1.f), accent(0.8f), h));
    ImVec2 t = measure(fontRegular, note * sc, shown);
    textAt(d, fontRegular, note * sc, snap({p.x + (box.x - t.x) * 0.5f, p.y + (box.y - t.y) * 0.5f - (held ? 0.f : 1.f)}), text(0.9f + 0.1f * h), shown);
}

bool rawButton(const char* id, const char* shown) {
    ImVec2 box = buttonSize(shown);
    ImVec2 p = snap(ImGui::GetCursorScreenPos());
    bool pressed = ImGui::InvisibleButton(id, box);
    blockButton(p, box, shown, ImGui::IsItemHovered(), ImGui::IsItemActive());
    return pressed;
}

bool rawButtonRow(const char* id, const char* label, const char* shown) {
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 box = buttonSize(shown);
    rowLabel(label, box.y);
    ImGui::SetCursorScreenPos({p.x + width - box.x - 1.f, p.y});
    return rawButton(id, shown);
}

// each language keeps its own name; the engine falls back to English for missing texts
void languageRow() {
    static constexpr const char* names[] = {"Automatic", "English", "Deutsch", "Español", "Français", "Italiano",
                                            "Português", "Nederlands", "Polski", "Türkçe", "Русский", "Українська"};
    const float sc = s();
    ImVec2 at = ImGui::GetCursorScreenPos();
    rowLabel("Language", 22.f * sc);
    // the chips wrap on their own below the label when twelve of them do not fit on one line
    ImGui::SetCursorScreenPos({at.x, at.y + 20.f * sc});
    int picked = int(i18n::chosen());
    if (chips("language", names, picked)) i18n::setLanguage(locale::Code(picked));
    if (i18n::autoMode())
        hint(i18n::fmt("Detected language: {}", locale::info(i18n::detected()).nativeName).c_str());
    hint("Automatic reads the Minecraft language, then the Windows language.");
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
    auto main = client::mainChoice();
    const char* mainName = mainclient::name(main.main);
    stat("Main client", *mainName ? std::string(mainName) : i18n::tr("none"));
    if (*mainName) stat("Camera & input", main.own ? "Facet" : mainName);
    stat("VSync", vsyncState(live), live.unsynced > 0.98f ? good(1.f) : 0);
    // the game's own rule: improved input response is not used while its VSync is off
    if (!gameopts::available()) stat("Input response", i18n::tr("not readable on this version"), amber(1.f));
    else if (response.option < 0) stat("Input response", i18n::tr("read once you are in a world"));
    else if (response.option && response.vsync == 0) stat("Input response", i18n::tr("On, but unused: the game's VSync is off"), amber(1.f));
    else if (response.option && response.running) stat("Input response", i18n::tr("On, in use by the game"), good(1.f));
    else if (response.option) stat("Input response", i18n::tr("On, but the game has not started it"), amber(1.f));
    else stat("Input response", i18n::tr("Off"));
    ImGui::Dummy({0.f, 4.f * sc});
    if (!client::facetFeel()) {
        paragraph(i18n::fmt("{} leads VSync, input response and the field of view. To set them here, switch Camera & input to Facet in the loader.",
                            mainName),
                  muted(1.f), note * sc);
        return;
    }

    // without video.ini the switches show what the game does now; before its options can be read in a world, what
    // options.txt said, so that the first click does not turn the other switch off
    video::Choice c;
    if (auto chosen = client::videoChoice()) c = *chosen;
    else {
        c = client::gameVideo().value_or(video::Choice{});
        if (frames::count()) c.vsync = live.unsynced < 0.5f;
        if (response.option >= 0) c.inputResponse = response.option == 1;
    }
    heading("Video");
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
    hint("Both apply at once. With VSync off and improved input response on, the game's own VSync stays on and Facet sends every frame without sync, so the game keeps its input response. Without Facet the game then runs with VSync.");
    if (*mainName) paragraph(i18n::tr(mainclient::vsyncNote(main.main)), muted(1.f), note * sc);
}

std::string aboutFacet() {
    auto main = client::mainChoice().main;
    if (main == mainclient::Kind::none)
        return i18n::tr("Facet runs on its own and only reads the game itself. If you play with a main client, pick it in the loader.");
    return i18n::fmt("Facet runs next to {}, takes none of its keys and only reads the game itself.", mainclient::name(main));
}

void statWithHeading(const char* label, const std::string& value, ImU32 color, const char* title);

void infoPage() {
    float sc = s();
    applyPickedKey();
    auto st = sigs::stats();
    stat("Facet", FACET_VERSION);
    stat("Minecraft", st.game.empty() ? i18n::tr("unknown") : st.game);
    bool older = !st.matched.empty() && st.matched != st.game;
    std::string found = older ? i18n::fmt("{} of {} found (from {})", st.found, st.total, st.matched)
                              : i18n::fmt("{} of {} found", st.found, st.total);
    stat("Signatures", found, st.total && st.found == st.total ? good(1.f) : amber(1.f));
    stat("Input", i18n::tr(gameinput::active() ? "GameInput, blocked in the menu" : "Window messages"));
    stat("Overlay", i18n::fmt("{:.2f} ms per frame", dx::overlayMs()));
    videoRows();

    ImGui::Dummy({0.f, 4.f * sc});
    static bool details = false;
    if (buttonRow("Frame and input timings", details ? "Hide details" : "Show details")) details = !details;
    if (details) {
        const auto report = frames::summary();
        if (!report.intervals) hint("Waiting for the first full minute of frames.");
        else {
            statWithHeading("FPS / p99", std::format("{:.0f} FPS / {:.1f} ms", report.fps, report.p99), 0, "Last complete minute");
            statWithHeading("Frames over 12 ms", std::format("{} / {}", report.slow, report.intervals), 0, nullptr);
            if (report.samples) {
                statWithHeading("Frames with mouse input", std::to_string(report.samples), 0, nullptr);
                statWithHeading("Mouse read to Present", std::format("{:.2f} ms", report.mouse), 0, nullptr);
                statWithHeading("Mouse read to handover", std::format("{:.2f} ms", report.handover), 0, nullptr);
                hint("Average from the last mouse read. Display latency is not included.");
            } else hint("No mouse samples in this minute.");
        }
    }

    heading("Menu");
    languageRow();
    ImGui::Dummy({0.f, 6.f * sc});
    bool waiting = input::capturingKey();
    std::string key = waiting ? i18n::tr("Press a key …") : keyName(input::menuKey());
    if (rawButtonRow("##menuKey", "Menu key", key.c_str()) && !waiting) {
        keyMessage.clear();
        input::captureKey(onKey);
    }
    if (!keyMessage.empty()) warning(keyMessage.c_str());
    else if (const char* clash = keyConflict(input::menuKey())) warning(clash);
    ImGui::Dummy({0.f, 6.f * sc});
    if (buttonRow("Ctrl+End works in game too", "Unload Facet")) client::requestUnload();
    ImGui::Dummy({0.f, 6.f * sc});
    if (buttonRow("Menu tour", "Show again")) tour::start();
    about::rows();
}

void lookToggle(const char* label, bool& value) {
    if (!toggleRow(label, value)) return;
    value = !value;
    saveLook();
}

// the menu's own settings: the accent, the glass and how it moves
void lookPage() {
    float sc = s();
    heading("Accent");
    Swatch picks[scheme::count];
    for (int i = 0; i < scheme::count; i++) picks[i] = {scheme::accents[i].name, scheme::accents[i].tint};
    // the own accent as the picker holds it; taken again from look.ini only when the loader changed it there
    static Own own;
    static unsigned synced = 0x1000000;
    if (shared.own != synced) {
        own = shared.own == scheme::Choice{}.own ? Own{} : Own::of(shared.own);
        synced = shared.own;
    }
    int picked = shared.rainbow ? -1 : shared.accent;
    if (ownSwatches("accent", picks, picked, own)) {
        shared.accent = picked;
        shared.rainbow = false;
        if (picked == scheme::count) synced = shared.own = own.rgb();
        saveScheme();
    }
    ImGui::Dummy({0.f, 2.f * sc});
    if (toggleRow("Rainbow", shared.rainbow)) {
        shared.rainbow = !shared.rainbow;
        saveScheme();
    }
    hint("Headers, switches and sliders take the accent, and so does the loader. The rainbow runs through every colour, each panel a little ahead of the last.");

    heading("Glass");
    if (slider("See-through", &look.glass, 0, glassMost, "%d %%")) saveLook();
    if (slider("Darken the world", &look.dim, 0, dimMost, "%d %%")) saveLook();
    lookToggle("Frosted glass", look.frost);
    hint("Lets the game show through the panels and behind them. Frosted glass blurs it, and over a bright world the panels let less through on their own, so text stays readable.");

    heading("Feel");
    if (toggleRow("Animations", shared.motion)) {
        shared.motion = !shared.motion;
        saveScheme();
    }
    lookToggle("Panels snap together", look.snap);
    lookToggle("Mouse hints along the bottom", look.hints);
    ImGui::Dummy({0.f, 6.f * sc});
    if (buttonRow("Panel positions", "Reset")) resetSpots();
    ImGui::Dummy({0.f, 6.f * sc});
    if (buttonRow("Accent, glass and feel", "Defaults")) {
        look = {};
        saveLook();
        shared = {};
        saveScheme();
    }
}

// The window of one module, of Info & Key or of Look: its own header with a close button, the description, the module's
// switch, then its settings in a scrolling area.
void moduleWindow() {
    if (selected == nothing) return;
    float sc = s();
    auto& list = modules::all();
    Module* m = selected >= 0 ? list[size_t(selected)] : nullptr;
    bool fresh = windowIn == 0.f;
    windowIn = shared.motion ? std::min(1.f, windowIn + ImGui::GetIO().DeltaTime / 0.12f) : 1.f;
    float k = 1.f - (1.f - windowIn) * (1.f - windowIn);
    ImVec2 view = display();
    ImVec2 size{std::round(std::min(windowW * sc, view.x - 16.f * sc)), 0.f};
    ImVec2 at = place(windowSpot, size);
    // up to the hints along the bottom of the display; a page not measured yet starts at the default height
    float most = std::max(std::min(220.f * sc, view.y - at.y), view.y - at.y - (look.hints ? 56.f : 16.f) * sc);
    size.y = std::round(std::min(windowTall > 0.f ? windowTall : windowH * sc, most));
    spots[windowSpot].seenSize = size;
    at.y += std::round((1.f - k) * 6.f * sc);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * k);
    if (beginPanel("##facet_window", at, size)) {
        ImDrawList* d = ImGui::GetWindowDrawList();
        ImVec2 end = at + size;
        float hh = std::round(headH * sc), more = std::round(26.f * sc);
        unsigned col = headerOf(windowSpot);
        float clear = clearOver(at, end, windowClearness());
        box(d, at, end, clear);
        shine(d, {at.x, at.y + hh}, end, clear);
        headerBar(d, at, {end.x, at.y + hh}, col);
        dragBar(windowSpot, at, {size.x - more, hh}, size);
        if (closeButton("close", {end.x - more, at.y}, more, rgba(white, 0.95f), rgba(mixRgb(col, black, 0.33f), 1.f))) openWindow(nothing);
        float gs = glyphSize(), mid = at.y + std::floor(hh * 0.5f), ts = 14.5f * sc;
        int icon = selected == lookPanel ? lookGlyph : selected == profilesPanel ? profileGlyph : infoGlyph;
        if (m)
            for (int c = 0; c < categoryCount; c++)
                if (m->category() == categories[c]) icon = c;
        glyph(d, snap({at.x + 10.f * sc, mid - gs * 0.5f}), icon, rgba(white, 1.f));
        float tx = at.x + 10.f * sc + gs + 8.f * sc;
        const char* title = m ? m->title().c_str() : i18n::tr(selected == lookPanel ? "Look" : selected == profilesPanel ? "Profiles" : "Info & Key");
        textFit(d, fontBold, ts, snap({tx, mid - ts * 0.62f}), rgba(white, 1.f), title, end.x - more - tx - 8.f * sc);

        float pad = std::round(16.f * sc), x = at.x + pad, width = size.x - pad * 2.f;
        float y = at.y + hh + std::round(12.f * sc);
        std::string about = m                      ? i18n::tr(m->about().c_str())
                            : selected == lookPanel ? i18n::tr("How the menu looks and moves. The accent and the animations go for the loader too, and nothing here costs anything while the menu is closed.")
                            : selected == profilesPanel ? i18n::tr("Every module's settings and switch in one go: keep a few under their own names, or share them as a code.")
                                                        : aboutFacet();
        y += aboutText(d, {x, y}, width, about, muted(1.f), note * sc) + std::round(10.f * sc);
        if (m) {
            bool live = usable(m);
            float sh = std::round(34.f * sc);
            ImVec2 ra = snap({x, y}), rb = snap({x + width, y + sh});
            float on = fadeTo(ImGui::GetID("state"), m->enabled() && live, 0.16f);
            d->AddRectFilled(ra, rb, mix(rgba(black, 0.28f), accent(0.14f), on));
            d->AddRect({ra.x - 1.f, ra.y - 1.f}, {rb.x + 1.f, rb.y + 1.f}, mix(rgba(outline, 1.f), accent(0.55f), on));
            if (on > 0.f) d->AddRectFilled({ra.x, rb.y - sh * on}, {ra.x + std::round(2.f * sc), rb.y}, accent(1.f));
            float ls = 14.5f * sc, smid = std::round((ra.y + rb.y) * 0.5f);
            const char* label = i18n::tr(!live ? "Not available" : m->enabled() ? "Enabled" : "Disabled");
            textAt(d, fontBold, ls, snap({ra.x + 12.f * sc, smid - ls * 0.62f}), !live ? bad(1.f) : text(0.6f + 0.4f * on), label);
            if (live) {
                ImGui::SetCursorScreenPos(snap({rb.x - 10.f * sc - 34.f * sc, smid - 9.f * sc}));
                if (toggle("enabled", m->enabled(), true)) {
                    m->setEnabled(!m->enabled());
                    if (m->enabled()) burst(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
                }
            }
            y = rb.y + std::round(14.f * sc);
        }
        // the area reaches 12 px past the text column so its scrollbar sits in the margin, not on the switches
        float gutter = std::round(12.f * sc);
        ImVec2 c0 = snap({x, y}), c1 = snap({end.x - pad + gutter, end.y - 4.f * sc});
        ImGui::SetCursorScreenPos(c0);
        if (fresh) ImGui::SetNextWindowScroll({0.f, 0.f});
#ifdef FACET_SHOTS
        if (shotScroll >= 0.f && !fresh) ImGui::SetNextWindowScroll({0.f, std::exchange(shotScroll, -1.f) * sc});
#endif
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.f, 0.f});
        // one area per page, so the height measured last frame always belongs to the page shown
        ImGui::PushID(selected);
        if (ImGui::BeginChild("settings", {c1.x - c0.x, std::max(1.f, c1.y - c0.y)}, 0, ImGuiWindowFlags_NoBackground)) {
            ImGuiWindow* w = ImGui::GetCurrentWindow();
            float right = std::min(w->WorkRect.Max.x, c1.x - gutter);
            w->WorkRect.Max.x = w->ContentRegionRect.Max.x = right;
            if (m) modulePage(m);
            else if (selected == lookPanel) lookPage();
            else if (selected == profilesPanel) profilepage::draw();
            else infoPage();
            ImGui::Dummy({0.f, 12.f * sc});
            if (w->ContentSize.y > 0.f) windowTall = (c0.y - at.y) + w->ContentSize.y + 4.f * sc;
        }
        ImGui::EndChild();
        ImGui::PopID();
        ImGui::PopStyleVar();
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

// along the bottom of the display, what the mouse does in the menu
void hintBar(ImDrawList* d, ImVec2 view) {
    static constexpr const char* hints[][2] = {{"Left click", "toggle"}, {"Right click", "settings"}, {"Drag", "move panels"}, {"Esc", "close"}};
    float sc = s(), ks = 11.f * sc, ws = 12.5f * sc, gap = 18.f * sc, keyPad = 6.f * sc, total = 0.f;
    for (auto& h : hints) total += measure(fontMono, ks, i18n::tr(h[0])).x + keyPad * 2.f + 6.f * sc + measure(fontRegular, ws, i18n::tr(h[1])).x + gap;
    float x = std::floor((view.x - total + gap) * 0.5f), y = std::floor(view.y - 40.f * sc);
    // the words have no ground of their own, so a bright world gets a dark plate behind them
    float pad = std::round(8.f * sc);
    ImVec2 from{x - pad, y - pad}, to{x + total - gap + pad, y + std::round(20.f * sc) + pad};
    if (float clear = clearOver(from, to, 1.f); clear < 1.f) d->AddRectFilled(from, to, rgba(ground, 1.f - clear));
    for (auto& h : hints) {
        const char* key = i18n::tr(h[0]);
        ImVec2 kt = measure(fontMono, ks, key);
        ImVec2 a{x, y}, b{x + kt.x + keyPad * 2.f, y + std::round(20.f * sc)};
        d->AddRectFilled(a, b, rgba(chip, 0.9f));
        d->AddRectFilled({a.x, b.y - 2.f}, b, rgba(black, 0.4f));
        d->AddRect({a.x - 1.f, a.y - 1.f}, {b.x + 1.f, b.y + 1.f}, rgba(outline, 0.9f));
        textAt(d, fontMono, ks, snap({a.x + keyPad, a.y + (b.y - a.y - kt.y) * 0.5f - 1.f}), text(0.9f), key);
        x = b.x + 6.f * sc;
        const char* what = i18n::tr(h[1]);
        textAt(d, fontRegular, ws, snap({x, a.y + (b.y - a.y - ws) * 0.5f - 1.f * sc}), rgba(soft, 0.85f), what);
        x += measure(fontRegular, ws, what).x + gap;
    }
}

// the world behind the panels, darker towards the bottom, and the hint bar
void backdrop() {
    ImVec2 view = display();
    ImGui::SetNextWindowPos({0.f, 0.f}, ImGuiCond_Always);
    ImGui::SetNextWindowSize(view, ImGuiCond_Always);
    constexpr ImGuiWindowFlags flags = panelFlags | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoFocusOnAppearing;
    if (ImGui::Begin("##facet_backdrop", nullptr, flags)) {
        ImDrawList* d = ImGui::GetWindowDrawList();
        float dim = float(look.dim) / 100.f;
        if (dim > 0.f) d->AddRectFilledMultiColor({0.f, 0.f}, view, rgba(black, dim * 0.55f), rgba(black, dim * 0.55f), rgba(black, dim), rgba(black, dim));
        if (look.hints) hintBar(d, view);
    }
    ImGui::End();
}


}

void frame() { applyLook(); }

void prefetchFonts() {
    if (fallbackRegular.empty()) fallbackRegular = readFont({L"segoeui.ttf", L"arial.ttf"});
    if (fallbackBold.empty()) fallbackBold = readFont({L"seguisb.ttf", L"segoeuib.ttf", L"segoeui.ttf"});
    if (fallbackMono.empty()) fallbackMono = readFont({L"consola.ttf", L"segoeui.ttf"});
}

void load(float scale) {
    auto& io = ImGui::GetIO();
    if (!fontRegular) {
        // Segoe UI as a merged fallback covers every language in lang/translations.json (Polish, Turkish,
        // Cyrillic) even where the embedded display font has no glyph for a letter. The files were read on Facet's
        // boot thread (prefetchFonts), so the first frame touches no file.
        auto merge = [](const std::vector<char>& data) {
            if (data.empty()) return;
            ImFontConfig cfg;
            cfg.MergeMode = true;
            cfg.FontDataOwnedByAtlas = false;
            ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<char*>(data.data()), int(data.size()), 16.f, &cfg);
        };
        // load embedded fonts first so we never waste startup I/O parsing Segoe UI from disk unless needed
        fontBrand = embeddedFont(2);
        if (fontBrand) merge(fallbackRegular);
        fontBrandBold = embeddedFont(3);
        if (fontBrandBold) merge(fallbackBold);
        fontMono = embeddedFont(4);
        if (fontMono) merge(fallbackMono);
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
    style.PopupRounding = 0.f;
    style.ItemSpacing = {8.f, 8.f};
    style.ScrollbarSize = 5.f;
    style.ScrollbarRounding = 0.f;
    style.AntiAliasedFill = true;
    style.AntiAliasedLines = true;
    style.Colors[ImGuiCol_WindowBg] = {0, 0, 0, 0};
    style.Colors[ImGuiCol_ChildBg] = {0, 0, 0, 0};
    style.Colors[ImGuiCol_PopupBg] = vec4(ground);
    style.Colors[ImGuiCol_Border] = vec4(edge);
    style.Colors[ImGuiCol_ScrollbarBg] = {0, 0, 0, 0};
    style.Colors[ImGuiCol_ScrollbarGrab] = vec4(track);
    style.Colors[ImGuiCol_ScrollbarGrabHovered] = vec4(edge);
    style.Colors[ImGuiCol_ScrollbarGrabActive] = vec4(dim);
    style.Colors[ImGuiCol_Text] = vec4(ink);
    style.Colors[ImGuiCol_TextDisabled] = vec4(grey);
    style.ScaleAllSizes(scale);
    // ScaleAllSizes truncates it to whole numbers, so below 1920x1080 the drawn cursor had size 0
    style.MouseCursorScale = std::max(1.f, style.MouseCursorScale);
    ImGui::GetStyle() = style;
}

ImFont* regular() { return fontRegular; }
ImFont* bold() { return fontBold; }
ImFont* mono() { return fontMono; }

ImU32 rgba(unsigned hex, float alpha) {
    float a = std::clamp(alpha, 0.f, 1.f) * ImGui::GetStyle().Alpha;
    return IM_COL32((hex >> 16) & 0xFF, (hex >> 8) & 0xFF, hex & 0xFF, int(a * 255.f + 0.5f));
}

ImU32 accent(float a) { return rgba(tint, a); }
ImU32 accent2(float a) { return rgba(tintLight, a); }
ImU32 headerShade(float a) { return rgba(header, a); }
ImU32 panel(float a) { return rgba(base, a); }
ImU32 raised(float a) { return rgba(chip, a); }
ImU32 line(float a) { return rgba(hairline, a); }
ImU32 text(float a) { return rgba(ink, a); }
ImU32 muted(float a) { return rgba(grey, a); }
ImU32 amber(float a) { return rgba(0xE3B474, a); }
ImU32 good(float a) { return rgba(0x7CD3A8, a); }
ImU32 bad(float a) { return rgba(0xE07A84, a); }

float corner() { return 0.f; }

// a square switch: a dark slot with a block that slides right and lights the slot in the accent
bool toggle(const char* id, bool on, bool usable) {
    float sc = s();
    ImVec2 size{std::round(34.f * sc), std::round(18.f * sc)};
    ImVec2 p = snap(ImGui::GetCursorScreenPos());
    bool clicked = ImGui::InvisibleButton(id, size) && usable;
    bool hovered = usable && ImGui::IsItemHovered();
    float k = fadeTo(ImGui::GetItemID(), on, 0.12f);
    float hk = fadeTo(ImGui::GetID("hover"), hovered);
    float a = usable ? 1.f : 0.4f;
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImVec2 q = p + size;
    d->AddRectFilled(p, q, mix(mix(rgba(track, a), rgba(trackHover, a), hk), mix(accent(a), accent2(a), hk), k));
    d->AddRect({p.x - 1.f, p.y - 1.f}, {q.x + 1.f, q.y + 1.f}, rgba(outline, a));
    float inset = std::round(3.f * sc), knob = size.y - inset * 2.f;
    float x = std::round(p.x + inset + (size.x - inset * 2.f - knob) * k);
    ImVec2 ka{x, p.y + inset}, kb{x + knob, p.y + inset + knob};
    d->AddRectFilled(ka, kb, mix(mix(rgba(dim, a), rgba(off, a), hk), rgba(white, a), k));
    d->AddRectFilled({ka.x, kb.y - 1.f}, kb, rgba(black, 0.25f * a));
    return clicked;
}

bool toggleRow(const char* label, bool on, bool usable) {
    float sc = s();
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    float size = 14.5f * sc, h = std::round(18.f * sc);
    textAt(ImGui::GetWindowDrawList(), fontRegular, size, snap({p.x, p.y + (h - size) * 0.5f - 1.f * sc}), text(usable ? 0.9f : 0.42f),
           i18n::tr(label));
    ImGui::SetCursorScreenPos({p.x + width - std::round(34.f * sc), p.y});
    bool clicked = toggle(label, on, usable);
    ImGui::Dummy({0.f, 6.f * sc});
    return clicked;
}

// square tabs in a row that wraps at the edge; the picked one takes the accent with dark type
bool chips(const char* id, std::span<const char* const> labels, int& picked) {
    float sc = s(), size = note * sc, gap = chipGap * sc;
    float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    ImDrawList* d = ImGui::GetWindowDrawList();
    bool changed = false;
    ImGui::PushID(id);
    for (int i = 0; i < int(labels.size()); i++) {
        const char* label = i18n::tr(labels[size_t(i)]);
        ImVec2 ts = measure(fontRegular, size, label), box = chipSize(label);
        // a chip that would run past the edge starts the next line
        if (i && ImGui::GetItemRectMax().x + gap + box.x <= right) ImGui::SameLine(0.f, gap);
        ImVec2 p = snap(ImGui::GetCursorScreenPos());
        if (!i) p.x += 1.f;
        ImGui::SetCursorScreenPos(p);
        ImVec2 q = p + box;
        ImGui::PushID(i);
        bool pressed = ImGui::InvisibleButton("chip", box);
        bool hover = ImGui::IsItemHovered();
        bool on = picked == i;
        float k = fadeTo(ImGui::GetItemID(), on, 0.12f), h = fadeTo(ImGui::GetID("hover"), hover);
        ImGui::PopID();
        ImVec2 at{std::round(p.x + (box.x - ts.x) * 0.5f), std::round(p.y + (box.y - ts.y) * 0.5f) - 1.f};
        d->AddRectFilled(p, q, mix(mix(rgba(chip, 1.f), rgba(chipHover, 1.f), h), accent(1.f), k));
        d->AddRectFilled({p.x, q.y - 2.f}, q, rgba(black, 0.3f));
        d->AddRect({p.x - 1.f, p.y - 1.f}, {q.x + 1.f, q.y + 1.f}, rgba(outline, 1.f));
        textAt(d, k > 0.5f ? fontBold : fontRegular, size, at, mix(mix(rgba(off, 1.f), text(1.f), h), rgba(onTint, 1.f), k), label);
        if (pressed && !on) {
            picked = i;
            changed = true;
        }
    }
    ImGui::PopID();
    return changed;
}

// colour blocks in a row, their names as tooltips; a white frame marks the picked one
namespace {

unsigned hsvRgb(float h, float sv, float v) {
    float r, g, b;
    ImGui::ColorConvertHSVtoRGB(h, sv, v, r, g, b);
    return unsigned(r * 255.f + 0.5f) << 16 | unsigned(g * 255.f + 0.5f) << 8 | unsigned(b * 255.f + 0.5f);
}

// the colour wheel laid out along a rect, left to right or top to bottom
void rainbow(ImDrawList* d, ImVec2 a, ImVec2 b, float alpha, bool down) {
    for (int i = 0; i < 6; i++) {
        float t0 = float(i) / 6.f, t1 = float(i + 1) / 6.f;
        ImU32 c0 = rgba(hsvRgb(t0, 1.f, 1.f), alpha), c1 = rgba(hsvRgb(t1 >= 1.f ? 0.f : t1, 1.f, 1.f), alpha);
        if (down)
            d->AddRectFilledMultiColor({a.x, a.y + (b.y - a.y) * t0}, {b.x, a.y + (b.y - a.y) * t1}, c0, c0, c1, c1);
        else
            d->AddRectFilledMultiColor({a.x + (b.x - a.x) * t0, a.y}, {a.x + (b.x - a.x) * t1, b.y}, c0, c1, c1, c0);
    }
}

// A soft colour wheel over a rect: white in the middle, every hue at its angle along the edge, red at the top. 48 slices,
// a multiple of 8, so the rect's corners are vertices and the fan fills it exactly.
void wheel(ImDrawList* d, ImVec2 a, ImVec2 b, float alpha) {
    constexpr int n = 48;
    ImVec2 c{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f}, half{(b.x - a.x) * 0.5f, (b.y - a.y) * 0.5f};
    ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    d->PrimReserve(3 * n, n + 2);
    auto i0 = ImDrawIdx(d->_VtxCurrentIdx);
    d->PrimWriteVtx(c, uv, rgba(white, alpha));
    for (int i = 0; i <= n; i++) {
        float t = float(i % n) / float(n), x = std::sin(t * 2.f * IM_PI), y = -std::cos(t * 2.f * IM_PI);
        float k = 1.f / std::max(std::abs(x), std::abs(y));
        d->PrimWriteVtx({c.x + x * k * half.x, c.y + y * k * half.y}, uv, rgba(hsvRgb(t, 0.72f, 1.f), alpha));
    }
    for (int i = 0; i < n; i++) {
        d->PrimWriteIdx(i0);
        d->PrimWriteIdx(ImDrawIdx(i0 + 1 + i));
        d->PrimWriteIdx(ImDrawIdx(i0 + 2 + i));
    }
}

// the wheel folded into a block's top right corner, so a picked own colour still reads as the own one
void wheelCorner(ImDrawList* d, ImVec2 p, ImVec2 q, float k, float alpha) {
    constexpr int n = 12;
    ImVec2 uv = ImGui::GetFontTexUvWhitePixel(), c{q.x, p.y};
    d->PrimReserve(3 * n, n + 2);
    auto i0 = ImDrawIdx(d->_VtxCurrentIdx);
    d->PrimWriteVtx(c, uv, rgba(white, alpha));
    for (int i = 0; i <= n; i++) {
        float t = float(i) / float(n);
        d->PrimWriteVtx({c.x - k + k * t, c.y + k * t}, uv, rgba(hsvRgb(t * 0.999f, 0.72f, 1.f), alpha));
    }
    for (int i = 0; i < n; i++) {
        d->PrimWriteIdx(i0);
        d->PrimWriteIdx(ImDrawIdx(i0 + 1 + i));
        d->PrimWriteIdx(ImDrawIdx(i0 + 2 + i));
    }
}

}

bool swatches(const char* id, std::span<const Swatch> colors, int& picked, bool lit) {
    // the frame around the picked block reaches past the row, so the row keeps that much room on every side
    float sc = s(), size = std::round(16.f * sc), step = size + std::round(8.f * sc), ring = std::ceil(4.f * sc);
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImVec2 row = snap(ImGui::GetCursorScreenPos());
    bool changed = false;
    ImGui::PushID(id);
    for (int i = 0; i < int(colors.size()); i++) {
        ImVec2 p{row.x + ring + float(i) * step, row.y + ring}, q{p.x + size, p.y + size};
        ImGui::SetCursorScreenPos(p);
        ImGui::PushID(i);
        bool pressed = ImGui::InvisibleButton("swatch", {size, size});
        bool hover = ImGui::IsItemHovered();
        ImGui::PopID();
        bool on = picked == i;
        float alpha = lit ? 1.f : 0.45f;
        // the own colour: a colour wheel until it is picked, then its colour with the wheel folded into a corner
        if (colors[size_t(i)].own && !on) {
            wheel(d, p, q, alpha);
        } else if (colors[size_t(i)].own) {
            d->AddRectFilled(p, q, rgba(colors[size_t(i)].rgb, alpha));
            wheelCorner(d, p, q, std::round(7.f * sc), alpha);
        } else {
            d->AddRectFilled(p, q, rgba(colors[size_t(i)].rgb, alpha));
        }
        d->AddRectFilled({p.x, q.y - 2.f}, q, rgba(black, 0.28f));
        d->AddRect({p.x - 1.f, p.y - 1.f}, {q.x + 1.f, q.y + 1.f}, rgba(outline, 1.f));
        float o = std::round(3.f * sc);
        if (on) d->AddRect({p.x - o, p.y - o}, {q.x + o, q.y + o}, text(0.95f), 0.f, 0, std::round(1.5f * sc));
        else if (hover) d->AddRect({p.x - o, p.y - o}, {q.x + o, q.y + o}, text(0.35f));
        if (hover) tip(i18n::tr(colors[size_t(i)].name), colors[size_t(i)].rgb);
        if (pressed && !on) {
            picked = i;
            changed = true;
        }
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(row);
    ImGui::Dummy({float(colors.size()) * step - std::round(8.f * sc) + ring * 2.f, size + ring * 2.f});
    return changed;
}

unsigned Own::rgb() const { return hsvRgb(std::fmod(std::max(h, 0.f), 360.f) / 360.f, std::clamp(s, 0.f, 100.f) / 100.f, std::clamp(v, 0.f, 100.f) / 100.f); }

Own Own::of(unsigned rgb) {
    float hh, ss, vv;
    ImGui::ColorConvertRGBtoHSV(float((rgb >> 16) & 0xFF) / 255.f, float((rgb >> 8) & 0xFF) / 255.f, float(rgb & 0xFF) / 255.f, hh, ss, vv);
    return {hh * 360.f, ss * 100.f, vv * 100.f};
}

void Own::load(const nlohmann::json& settings, const char* key) {
    *this = {};
    auto it = settings.find(key);
    if (it == settings.end() || !it->is_array() || it->size() != 3) return;
    float x[3]{};
    for (size_t k = 0; k < 3; k++) x[k] = (*it)[k].is_number() ? (*it)[k].get<float>() : 0.f;
    *this = {std::clamp(x[0], 0.f, 360.f), std::clamp(x[1], 0.f, 100.f), std::clamp(x[2], 0.f, 100.f)};
}

void Own::store(nlohmann::json& settings, const char* key) const {
    auto keep = [](float x) { return std::round(x * 100.f) / 100.f; };
    settings[key] = {keep(h), keep(s), keep(v)};
}

bool ownSwatches(const char* id, std::span<const Swatch> colors, int& picked, Own& own, bool lit) {
    std::vector<Swatch> all(colors.begin(), colors.end());
    int ownIndex = int(all.size());
    all.push_back({"Custom color", own.rgb(), true});
    int before = picked;
    bool changed = swatches(id, all, picked, lit);
    if (changed && picked == ownIndex && before >= 0 && before < ownIndex && own == Own{}) own = Own::of(colors[size_t(before)].rgb);
    if (picked == ownIndex && lit) changed |= colorEdit(id, own.h, own.s, own.v);
    return changed;
}

bool ownChips(const char* id, std::span<const char* const> labels, int& picked, Own& own) {
    bool changed = chips(id, labels, picked);
    if (picked == int(labels.size()) - 1) {
        ImGui::Dummy({0.f, 2.f * s()});
        changed |= colorEdit(id, own.h, own.s, own.v);
    }
    return changed;
}

namespace {

int hexOnly(ImGuiInputTextCallbackData* data) {
    ImWchar c = data->EventChar;
    if (c == '#') return 0;
    if (c >= 'a' && c <= 'f') data->EventChar = ImWchar(c - 'a' + 'A');
    return std::isxdigit(int(data->EventChar)) ? 0 : 1;
}

// "#F28DB2", "F28DB2" or "#F8B"
bool parseHex(const char* text, unsigned& rgb) {
    if (*text == '#') text++;
    size_t n = std::strlen(text);
    if (n != 6 && n != 3) return false;
    unsigned v = 0;
    for (size_t i = 0; i < n; i++) {
        if (!std::isxdigit(static_cast<unsigned char>(text[i]))) return false;
        unsigned digit = unsigned(std::isdigit(static_cast<unsigned char>(text[i])) ? text[i] - '0' : std::toupper(text[i]) - 'A' + 10);
        v = v * 16 + digit;
        if (n == 3) v = v * 16 + digit;
    }
    rgb = v;
    return true;
}

// a square marker with a light and a dark ring, so it shows on any colour
void marker(ImDrawList* d, ImVec2 c, float r) {
    ImVec2 a = snap({c.x - r, c.y - r}), b{a.x + r * 2.f, a.y + r * 2.f};
    d->AddRect({a.x - 1.f, a.y - 1.f}, {b.x + 1.f, b.y + 1.f}, rgba(black, 0.9f));
    d->AddRect(a, b, rgba(white, 1.f), 0.f, 0, 2.f);
    d->AddRect({a.x + 2.f, a.y + 2.f}, {b.x - 2.f, b.y - 2.f}, rgba(black, 0.6f));
}

std::unordered_map<ImGuiID, std::array<char, 12>> hexTexts;

}

bool colorEdit(const char* id, float& hue, float& saturation, float& brightness) {
    float sc = s();
    ImGui::PushID(id);
    ImGuiStorage* store = ImGui::GetStateStorage();
    ImGuiID openId = ImGui::GetID("##open"), seenId = ImGui::GetID("##seen"), typingId = ImGui::GetID("##typing");
    int frame = ImGui::GetFrameCount();
    if (store->GetInt(seenId, -10) < frame - 1) store->SetFloat(openId, 0.f);
    store->SetInt(seenId, frame);
    float open = std::min(1.f, store->GetFloat(openId, 0.f) + ImGui::GetIO().DeltaTime / 0.14f);
    store->SetFloat(openId, open);

    float side = std::round(132.f * sc), bar = std::round(14.f * sc), gap = std::round(8.f * sc), pad = std::round(10.f * sc);
    float column = std::round(104.f * sc), full = side + pad * 2.f;
    float shown = std::round(full * (1.f - (1.f - open) * (1.f - open)));
    ImVec2 at = snap(ImGui::GetCursorScreenPos());
    float width = std::min(std::floor(ImGui::GetContentRegionAvail().x), pad * 3.f + side + gap + bar + column);
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->PushClipRect(at, {at.x + width, at.y + shown}, true);
    d->AddRectFilled(at, {at.x + width, at.y + full}, rgba(black, 0.25f));
    d->AddRect(at, {at.x + width, at.y + full}, rgba(edge, 1.f));

    float h = std::clamp(hue / 360.f, 0.f, 1.f), sv = std::clamp(saturation / 100.f, 0.f, 1.f), v = std::clamp(brightness / 100.f, 0.f, 1.f);
    ImVec2 f{at.x + pad, at.y + pad}, g{f.x + side, f.y + side};
    ImGui::SetCursorScreenPos(f);
    ImGui::InvisibleButton("field", {side, side});
    if (ImGui::IsItemActive()) {
        ImVec2 m = ImGui::GetIO().MousePos;
        sv = std::clamp((m.x - f.x) / side, 0.f, 1.f);
        v = std::clamp(1.f - (m.y - f.y) / side, 0.f, 1.f);
    }
    ImU32 pure = rgba(hsvRgb(h >= 1.f ? 0.f : h, 1.f, 1.f), 1.f), clear = rgba(black, 0.f), dark = rgba(black, 1.f), light = rgba(white, 1.f);
    d->AddRectFilledMultiColor(f, g, light, pure, pure, light);
    d->AddRectFilledMultiColor(f, g, clear, clear, dark, dark);
    d->AddRect({f.x - 1.f, f.y - 1.f}, {g.x + 1.f, g.y + 1.f}, rgba(outline, 1.f));

    ImVec2 hb{g.x + gap, f.y}, he{hb.x + bar, g.y};
    ImGui::SetCursorScreenPos(hb);
    ImGui::InvisibleButton("hue", {bar, side});
    if (ImGui::IsItemActive()) h = std::clamp((ImGui::GetIO().MousePos.y - hb.y) / side, 0.f, 0.9999f);
    rainbow(d, hb, he, 1.f, true);
    d->AddRect({hb.x - 1.f, hb.y - 1.f}, {he.x + 1.f, he.y + 1.f}, rgba(outline, 1.f));
    float hy = std::round(hb.y + h * side);
    d->AddRectFilled({hb.x - 3.f, hy - 3.f}, {he.x + 3.f, hy + 3.f}, rgba(black, 0.9f));
    d->AddRectFilled({hb.x - 2.f, hy - 2.f}, {he.x + 2.f, hy + 2.f}, rgba(white, 1.f));
    marker(d, {f.x + sv * side, f.y + (1.f - v) * side}, std::round(4.f * sc));

    unsigned now = hsvRgb(h >= 1.f ? 0.f : h, sv, v);
    float cx = he.x + pad;
    float cw = std::max(0.f, at.x + width - pad - cx);
    ImVec2 pa{cx, f.y}, pb{cx + cw, f.y + std::round(44.f * sc)};
    d->AddRectFilled(pa, pb, rgba(now, 1.f));
    d->AddRectFilled({pa.x, pb.y - 2.f}, pb, rgba(black, 0.28f));
    d->AddRect({pa.x - 1.f, pa.y - 1.f}, {pb.x + 1.f, pb.y + 1.f}, rgba(outline, 1.f));

    float label = std::round(11.f * sc);
    textAt(d, fontMono, label, {cx, pb.y + std::round(10.f * sc)}, rgba(dim, 1.f), i18n::tr("Hex code"));
    auto& text = hexTexts[ImGui::GetID("##hex")];
    if (!store->GetBool(typingId, false)) std::snprintf(text.data(), text.size(), "#%06X", now);
    float fieldY = pb.y + std::round(10.f * sc) + label + std::round(6.f * sc);
    textField("hex", "#RRGGBB", text.data(), text.size(), snap({cx, fieldY}), cw, false, hexOnly);
    bool typing = ImGui::IsItemActive();
    store->SetBool(typingId, typing);
    unsigned typed = 0;
    if (typing && parseHex(text.data(), typed) && typed != now) {
        float r = float((typed >> 16) & 0xFF) / 255.f, gg = float((typed >> 8) & 0xFF) / 255.f, b = float(typed & 0xFF) / 255.f;
        float nh, ns, nv;
        ImGui::ColorConvertRGBtoHSV(r, gg, b, nh, ns, nv);
        if (ns > 0.f && nv > 0.f) h = nh;
        sv = ns;
        v = nv;
    }
    float rgbY = fieldY + std::round(26.f * sc) + std::round(8.f * sc);
    textAt(d, fontMono, label, {cx, rgbY}, rgba(dim, 1.f),
           std::format("R {}  G {}  B {}", (now >> 16) & 0xFF, (now >> 8) & 0xFF, now & 0xFF));
    d->PopClipRect();

    auto moved = [](float a, float b) { return std::fabs(a - b) > 0.001f; };
    bool changed = moved(h * 360.f, hue) || moved(sv * 100.f, saturation) || moved(v * 100.f, brightness);
    if (changed) {
        hue = h * 360.f;
        saturation = sv * 100.f;
        brightness = v * 100.f;
    }
    ImGui::SetCursorScreenPos(at);
    ImGui::Dummy({width, shown + std::round(4.f * sc)});
    ImGui::PopID();
    return changed;
}

namespace {

// label on the left, the value in mono on the right, a flat track below with an accent fill and a block for a handle
struct Track {
    ImVec2 a;
    float width, left, right;
};

constexpr float handleW = 8.f, trackH = 20.f;

// The dragged row stays solid on its own plate while the rest of the menu turns see-through, so its value stays
// readable over the game. True when the plate is up; the row pops the alpha it pushed.
bool plateHeld(const char* label) {
    if (ImGui::GetActiveID() != ImGui::GetID(label) || fade >= 1.f) return false;
    float sc = s();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x, pad = 8.f * sc;
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, openAlpha);
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImVec2 a{p.x - pad, p.y - pad}, b{p.x + w + pad, p.y + 42.f * sc + pad};
    // the page's scroll area clips at the text column, and the plate reaches past it on both sides
    d->PushClipRect(a, b, false);
    d->AddRectFilled(a, b, rgba(ground, 0.97f));
    d->PopClipRect();
    return true;
}

Track sliderHead(const char* label, const char* shown) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    float size = 14.5f * sc, vs = 11.5f * sc;
    ImVec2 vt = measure(fontMono, vs, shown);
    textAt(d, fontRegular, size, snap({p.x, p.y - 1.f * sc}), text(0.9f), i18n::tr(label));
    textAt(d, fontMono, vs, snap({p.x + width - vt.x, p.y + (size - vs) * 0.5f}), accent2(1.f), shown);
    ImGui::Dummy({width, size + 1.f * sc});
    ImVec2 a = ImGui::GetCursorScreenPos();
    float half = std::round(handleW * sc) * 0.5f + 1.f;
    return {a, width, a.x + half, a.x + width - half};
}

void sliderTrack(const Track& t, float from, float x, bool hot) {
    float sc = s();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float cy = std::round(t.a.y + trackH * sc * 0.5f), th = std::max(2.f, std::round(2.f * sc));
    float x0 = t.a.x + 1.f, x1 = t.a.x + t.width - 1.f;
    d->AddRectFilled({x0, cy - th}, {x1, cy + th}, rgba(black, 0.35f));
    d->AddRect({x0 - 1.f, cy - th - 1.f}, {x1 + 1.f, cy + th + 1.f}, rgba(outline, 1.f));
    d->AddRectFilled({std::min(from, x), cy - th}, {std::max(from, x), cy + th}, accent(1.f));
    float k = fadeTo(ImGui::GetItemID(), hot);
    float hw = std::round(handleW * sc), hh = std::round(16.f * sc);
    ImVec2 a = snap({x - hw * 0.5f, cy - hh * 0.5f}), b{a.x + hw, a.y + hh};
    d->AddRect({a.x - 1.f, a.y - 1.f}, {b.x + 1.f, b.y + 1.f}, rgba(outline, 1.f));
    d->AddRectFilled(a, b, mix(rgba(soft, 1.f), rgba(white, 1.f), k));
    d->AddRectFilled({a.x, b.y - 2.f}, b, rgba(black, 0.3f));
}

}

bool slider(const char* label, int* value, int min, int max, const char* format, bool seeThrough) {
    float sc = s();
    char shown[32];
    std::snprintf(shown, sizeof(shown), format, *value);
    bool held = seeThrough && plateHeld(label);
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
        fadeAsked |= seeThrough;
    }
    float k = float(*value - min) / float(std::max(1, max - min));
    sliderTrack(t, t.a.x + 1.f, t.left + (t.right - t.left) * k, ImGui::IsItemHovered() || ImGui::IsItemActive());
    if (held) ImGui::PopStyleVar();
    ImGui::Dummy({0.f, 4.f * sc});
    return changed;
}

bool sliderf(const char* label, float* value, float min, float max, float step, float reset, const char* format) {
    float sc = s();
    char shown[32];
    std::snprintf(shown, sizeof(shown), format, *value);
    bool held = plateHeld(label);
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
    float from = min < 0.f && max > 0.f ? t.left + (t.right - t.left) * (-min / (max - min)) : t.a.x + 1.f;
    sliderTrack(t, from, x, ImGui::IsItemHovered() || ImGui::IsItemActive());
    if (held) ImGui::PopStyleVar();
    ImGui::Dummy({0.f, 4.f * sc});
    return *value != before;
}

bool button(const char* label) {
    const char* shown = i18n::tr(label);
    ImVec2 box = buttonSize(shown);
    ImVec2 p = snap(ImGui::GetCursorScreenPos());
    ImGui::SetCursorScreenPos(p);
    bool pressed = ImGui::InvisibleButton(label, box);
    blockButton(p, box, shown, ImGui::IsItemHovered(), ImGui::IsItemActive());
    return pressed;
}

void hint(const char* t) { paragraph(i18n::tr(t), muted(1.f), note * s()); }

void warning(const char* t) {
    float sc = s();
    float size = 13.f * sc, left = 14.f * sc, right = 12.f * sc, padY = 8.f * sc;
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float width = ImGui::GetContentRegionAvail().x, textW = std::max(size, width - left - right);
    const char* shown = i18n::tr(t);
    float textH = aboutText(nullptr, {}, textW, shown, 0, size);
    ImVec2 a = snap(p), b = snap({p.x + width, p.y + textH + padY * 2.f});
    d->AddRectFilled(a, b, amber(0.07f));
    d->AddRect(a, b, amber(0.28f));
    d->AddRectFilled(a, {a.x + std::round(2.f * sc), b.y}, amber(1.f));
    aboutText(d, {a.x + left, a.y + padY}, textW, shown, amber(1.f), size);
    ImGui::Dummy({width, b.y - a.y + 1.f * sc});
}

namespace {

// a divider with a name in the middle and the rule fading out towards both edges; returns the height it took
float section(ImDrawList* d, ImVec2 p, float width, const char* shown) {
    float sc = s(), size = 13.f * sc, gap = 10.f * sc;
    ImVec2 tt = measure(fontBold, size, shown);
    float x = std::floor(p.x + (width - tt.x) * 0.5f), y = std::floor(p.y + tt.y * 0.55f);
    if (x - gap > p.x) d->AddRectFilledMultiColor({p.x, y}, {x - gap, y + 1.f}, line(0.f), line(1.f), line(1.f), line(0.f));
    if (x + tt.x + gap < p.x + width)
        d->AddRectFilledMultiColor({x + tt.x + gap, y}, {p.x + width, y + 1.f}, line(1.f), line(0.f), line(0.f), line(1.f));
    textAt(d, fontBold, size, snap({x, p.y}), text(0.96f), shown);
    return tt.y;
}

}

namespace {

void statWithHeading(const char* label, const std::string& value, ImU32 color, const char* title) {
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
    else if (title && *title) {
        p.y += std::round(4.f * sc);
        p.y += section(d, p, width, i18n::tr(title)) + std::round(6.f * sc);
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

}

void stat(const char* label, const std::string& value, ImU32 color) { statWithHeading(label, value, color, "Live session"); }

// a section title between two rules
void heading(const char* t) {
    float sc = s();
    ImGui::Dummy({0.f, 6.f * sc});
    ImVec2 p = ImGui::GetCursorScreenPos();
    float width = ImGui::GetContentRegionAvail().x;
    float h = section(ImGui::GetWindowDrawList(), p, width, i18n::tr(t));
    ImGui::Dummy({width, h + 6.f * sc});
}

void notice(const char* message) {
    float sc = s(), size = note * sc;
    ImDrawList* d = ImGui::GetForegroundDrawList();
    ImVec2 t = measure(fontRegular, size, message);
    ImVec2 pad{16.f * sc, 9.f * sc};
    float dot = std::round(6.f * sc), lead = dot + 10.f * sc;
    float w = t.x + lead + pad.x * 2.f;
    ImVec2 a = snap({(ImGui::GetIO().DisplaySize.x - w) * 0.5f, 24.f * sc}), b = snap({a.x + w, a.y + t.y + pad.y * 2.f});
    float sh = std::max(2.f, std::round(3.f * sc));
    d->AddRectFilled({a.x + sh, a.y + sh}, {b.x + sh, b.y + sh}, rgba(black, 0.34f));
    d->AddRectFilled(a, b, rgba(ground, 0.96f));
    d->AddRect({a.x - 1.f, a.y - 1.f}, {b.x + 1.f, b.y + 1.f}, rgba(outline, 1.f));
    d->AddRectFilled(a, {b.x, a.y + std::round(2.f * sc)}, rgba(header, 1.f));
    float my = std::round((a.y + b.y) * 0.5f);
    d->AddRectFilled({a.x + pad.x, my - dot * 0.5f}, {a.x + pad.x + dot, my + dot * 0.5f}, accent(1.f));
    textAt(d, fontRegular, size, {a.x + pad.x + lead, a.y + pad.y}, text(1.f), message);
}

float cardHeader() { return std::round(headH * s()); }

float card(ImDrawList* d, ImVec2 a, ImVec2 b, const char* title) {
    float sc = s(), hh = cardHeader(), ts = 14.5f * sc;
    box(d, a, b, 0.f);
    headerBar(d, a, {b.x, a.y + hh}, headerOf(0));
    textFit(d, fontBold, ts, snap({a.x + 10.f * sc, a.y + std::floor(hh * 0.5f) - ts * 0.62f}), rgba(white, 1.f), title, b.x - a.x - 20.f * sc);
    return a.y + hh;
}

void show(const Module* m) {
    auto& list = modules::all();
    auto it = std::find(list.begin(), list.end(), m);
    if (it != list.end()) openWindow(int(it - list.begin()));
}

bool buttonRow(const char* label, const char* action) {
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 box = buttonSize(i18n::tr(action));
    rowLabel(label, box.y);
    ImGui::SetCursorScreenPos({p.x + width - box.x - 1.f, p.y});
    return button(action);
}

void write(ImDrawList* d, ImFont* f, float size, ImVec2 p, ImU32 c, std::string_view t, float room) {
    if (room > 0.f) textFit(d, f, size, p, c, t, room);
    else textAt(d, f, size, p, c, t);
}

void lines(std::string_view t, ImU32 c) { paragraph(t, c, note * s()); }

Typed field(const char* id, char* buf, size_t size, const char* hintText, float width) {
    Typed t;
    t.entered = textField(id, hintText, buf, size, snap(ImGui::GetCursorScreenPos()), width, false);
    t.changed = ImGui::IsItemEdited();
    return t;
}

void flyOff(ImVec2 a, ImVec2 b) { burst(a, b); }

nlohmann::json lookState() {
    readLook();
    scheme::Choice c = client::schemeChoice();
    std::string accent = c.accent == scheme::count ? "own" : scheme::accents[std::clamp(c.accent, 0, scheme::count - 1)].name;
    std::ranges::transform(accent, accent.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    nlohmann::json j = {{"accent", accent}, {"rainbow", c.rainbow}, {"motion", c.motion}, {"glass", look.glass}, {"dim", look.dim},
                        {"frost", look.frost}, {"snap", look.snap}, {"hints", look.hints}};
    if (c.accent == scheme::count) j["own"] = std::format("#{:06X}", c.own & 0xFFFFFF);
    return j;
}

void setLook(const nlohmann::json& j) {
    readLook();
    scheme::Choice c = client::schemeChoice();
    if (auto it = j.find("accent"); it != j.end() && it->is_string()) {
        std::string want = it->get<std::string>();
        unsigned own = 0;
        if (want == "own" && parseHex(config::read(j, "own", std::string()).c_str(), own)) {
            c.accent = scheme::count;
            c.own = own;
        }
        for (int i = 0; i < scheme::count; i++) {
            std::string_view n = scheme::accents[i].name;
            if (std::ranges::equal(n, want, [](char x, char y) { return std::tolower((unsigned char)x) == std::tolower((unsigned char)y); }))
                c.accent = i;
        }
    }
    c.rainbow = config::read(j, "rainbow", c.rainbow);
    c.motion = config::read(j, "motion", c.motion);
    look.glass = std::clamp(config::read(j, "glass", look.glass), 0, glassMost);
    look.dim = std::clamp(config::read(j, "dim", look.dim), 0, dimMost);
    look.frost = config::read(j, "frost", look.frost);
    look.snap = config::read(j, "snap", look.snap);
    look.hints = config::read(j, "hints", look.hints);
    saveLook();
    client::chooseScheme(c);
}

std::span<const char* const> categoryNames() { return categories; }

bool panelRect(std::string_view key, ImVec2& a, ImVec2& b) {
    for (int i = 0; i <= panelCount; i++) {
        const Spot& spot = spots[i];
        if (key != spotKeys[i] || spot.seenFrame < ImGui::GetFrameCount() - 1) continue;
        a = spot.seenAt;
        b = spot.seenAt + spot.seenSize;
        return true;
    }
    return false;
}

bool rowRect(const Module* m, ImVec2& a, ImVec2& b) {
    auto& list = modules::all();
    auto it = std::find(list.begin(), list.end(), m);
    size_t i = size_t(it - list.begin());
    if (it == list.end() || i >= rowsDrawn.size() || rowsDrawn[i].frame < ImGui::GetFrameCount() - 1) return false;
    a = rowsDrawn[i].at.a;
    b = rowsDrawn[i].at.b;
    return true;
}

bool moduleUsable(const Module* m) { return usable(m); }

void showPage(Page page) { openWindow(page == Page::info ? infoPanel : page == Page::look ? lookPanel : nothing); }

void clearSearch() { search[0] = 0; moduleFilter = 0; }

// item textures are 16 pixels; ImGui's linear filter would smear them when drawn larger
void pixelImage(ImDrawList* d, ImTextureID texture, ImVec2 a, ImVec2 b, float alpha) {
    auto& io = ImGui::GetPlatformIO();
    if (io.DrawCallback_SetSamplerNearest) d->AddCallback(io.DrawCallback_SetSamplerNearest, nullptr);
    d->AddImage(texture, a, b, {0, 0}, {1, 1}, rgba(white, alpha));
    if (io.DrawCallback_SetSamplerLinear) d->AddCallback(io.DrawCallback_SetSamplerLinear, nullptr);
}

// The card after injecting is the menu's first panel on its own, in solid ground: the dark header with the wordmark,
// version and a check, one row with the menu key, and the accent line under the header as the time left. Sparks fly off
// the crystal once it has landed, like off a module that turns on.
sparks::Pool landing;

void card(ImDrawList* d, ImVec2 a, ImVec2 b, float hh, float left) {
    float px = std::max(1.f, std::round(2.f * s()));
    box(d, a, b, 0.f);
    d->AddRectFilled(a, {b.x, a.y + hh}, rgba(headDark, 1.f));
    // the time left, on the line the menu's own header ends in
    float line = a.y + hh - px;
    d->AddRectFilled({a.x, line}, {b.x, a.y + hh}, rgba(mixRgb(headerOf(0), headDark, 0.55f), 1.f));
    if (left > 0.f) d->AddRectFilled({a.x, line}, {std::round(a.x + (b.x - a.x) * std::clamp(left, 0.f, 1.f)), a.y + hh}, accent(1.f));
}

void welcome(float alpha, float left, float since) {
    if (alpha <= 0.f) return;
    float sc = s();
    ImDrawList* d = ImGui::GetForegroundDrawList();
    ImFont* face = fontBrand ? fontBrand : fontRegular;
    std::string key = keyName(input::menuKey()), rest = i18n::tr("opens the menu"), state = i18n::tr("Loaded");
    float hh = std::round(36.f * sc), rh = std::round(40.f * sc), padX = std::round(14.f * sc);
    float lh = std::round(15.f * sc), monoSize = 11.5f * sc, restSize = 14.5f * sc;
    float px = std::max(1.f, std::round(2.f * sc)), gs = glyphSize();

    std::string_view version = "v" FACET_VERSION;
    float wordW = logo::width(lh), versionW = measure(fontMono, monoSize, version).x;
    float stateW = measure(fontMono, monoSize, state).x;
    ImVec2 kt = measure(fontMono, monoSize, key), rt = measure(face, restSize, rest);
    ImVec2 keyPad{std::round(7.f * sc), std::round(3.f * sc)};
    float chipW = std::round(kt.x + keyPad.x * 2.f), chipH = std::round(kt.y + keyPad.y * 2.f) + px;
    float headW = padX + wordW + 8.f * sc + versionW + 32.f * sc + gs + 7.f * sc + stateW + padX;
    float rowW = padX + chipW + 9.f * sc + rt.x + padX;
    float w = std::round(std::max({headW, rowW, 300.f * sc}));
    float motion = shared.motion ? 1.f : 0.f;
    ImVec2 a = snap({(display().x - w) * 0.5f, 26.f * sc - std::round((1.f - alpha) * 10.f * sc * motion)});
    ImVec2 b{a.x + w, a.y + hh + rh};

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    shadows = true;
    card(d, a, b, hh, left);

    float mid = a.y + std::floor(hh * 0.5f);
    ImVec2 wp = snap({a.x + padX, mid - lh * 0.5f - 1.f * sc});
    logo::draw(d, wp, lh, alpha, false);
    textAt(d, fontMono, monoSize, snap({wp.x + wordW + 8.f * sc, mid - 7.f * sc}), rgba(dim, 1.f), version);
    float sx = b.x - padX - stateW;
    glyph(d, snap({sx - 7.f * sc - gs, mid - gs * 0.5f}), checkGlyph, accent(1.f));
    textAt(d, fontMono, monoSize, snap({sx, mid - 7.f * sc}), rgba(grey, 1.f), state);

    float ry = a.y + hh, ky = std::round(ry + (rh - chipH) * 0.5f);
    ImVec2 ka{a.x + padX + 1.f, ky}, kb{ka.x + chipW, ky + chipH};
    d->AddRectFilled(ka, kb, rgba(chip, 1.f));
    d->AddRectFilled({ka.x, kb.y - px}, kb, rgba(black, 0.35f));
    d->AddRect({ka.x - 1.f, ka.y - 1.f}, {kb.x + 1.f, kb.y + 1.f}, rgba(outline, 1.f));
    textAt(d, fontMono, monoSize, snap({ka.x + keyPad.x, ka.y + keyPad.y - 1.f * sc}), text(1.f), key);
    textAt(d, face, restSize, snap({kb.x + 9.f * sc, ry + (rh - rt.y) * 0.5f - 1.f * sc}), rgba(off, 1.f), rest);
    shadows = false;
    ImGui::PopStyleVar();

    static bool landed = false;
    if (motion > 0.f && !landed && since > 0.35f) {
        landed = true;
        float tip = wp.x + (logo::wF + logo::gFA + logo::wA * 0.45f) * lh;
        landing.burst({tip - 0.25f * lh, wp.y - 0.3f * lh}, {tip + 0.25f * lh, wp.y + 0.6f * lh}, sc);
    }
    landing.draw(d, mixRgb(tint, white, 0.4f), sc);
}

void holdSolid() { fadeHeld = true; }

#ifdef FACET_SHOTS
namespace {

// screenshot builds walk through fixed pages, so every layout can be captured without clicking
int moduleIndex(std::string_view name) {
    auto& all = modules::all();
    for (size_t i = 0; i < all.size(); i++)
        if (all[i]->name() == name) return int(i);
    return nothing;
}

void shotModule(std::string_view name, nlohmann::json settings) {
    int i = moduleIndex(name);
    if (i < 0) return;
    Module* m = modules::all()[size_t(i)];
    config::module(m->name())["settings"] = std::move(settings);
    m->readSettings();
    m->setEnabled(true);
}

void shotTour() {
    static double start = -1.0;
    static int shownStep = -1;
    // FACET_SHOT_FROM skips the steps before it, for a run that only needs the last pages; tools/cross.sh shots always
    // sets it, so a screenshot build that reached a player never clicks through the menu or rewrites config.json by itself
    static const int from = [] {
        char value[8]{};
        DWORD n = GetEnvironmentVariableA("FACET_SHOT_FROM", value, sizeof(value));
        if (!n) return -1;
        return n < sizeof(value) ? std::max(0, std::atoi(value)) : 0;
    }();
    if (from < 0) return;
    double now = ImGui::GetTime();
    if (start < 0.0) start = now;
    int step = from + int((now - start) / 4.0);
    if (step == shownStep) return;
    shownStep = step;
    int crystal = moduleIndex("Crystal Optimizer"), counter = moduleIndex("Item Counter"),
        itemGlow = moduleIndex("Totem Highlight"), crosshair = moduleIndex("Custom Crosshair");
    switch (step) {
    case 0: openWindow(crystal); break;
    case 1: openWindow(crosshair); break;
    case 2: openWindow(lookPanel); break;
    case 3: i18n::setGerman(true); client::chooseScheme({.accent = 1}); openWindow(crosshair); break;
    case 4: client::chooseScheme({.accent = 1, .rainbow = true}); openWindow(itemGlow); std::snprintf(search, sizeof(search), "to"); break;
    case 5: client::chooseScheme({}); openWindow(counter); search[0] = 0; break;
    case 6: i18n::setGerman(false); openWindow(nothing); break;
    case 7: tour::start(); break;
    case 8: tour::jump(1); break;
    case 9: tour::jump(2); break;
    case 10: i18n::setGerman(true); tour::jump(3); break;
    case 11: i18n::setGerman(false); tour::jump(4); break;
    case 12: tour::jump(5); break;
    case 13: tour::jump(6); break;
    case 14: tour::jump(7); break;
    case 15: i18n::setGerman(true); tour::jump(1); break;
    case 16:
        i18n::setGerman(false);
        tour::skip();
        profilepage::demo();
        openWindow(profilesPanel);
        break;
    case 17: i18n::setGerman(true); break;
    case 18:
        i18n::setGerman(false);
        shotModule("FPS", {{"frameTime", true}, {"lows", true}, {"graph", true}});
        shotModule("CPS", {{"best", true}});
        openWindow(moduleIndex("FPS"));
        break;
    case 19:
        i18n::setGerman(true);
        shotModule("FPS", {{"frameTime", true}, {"lows", true}, {"graph", true}, {"style", 1}, {"color", 2}});
        openWindow(moduleIndex("CPS"));
        break;
    case 20:
        i18n::setGerman(false);
        shotModule("Fight Stats", {});
        openWindow(moduleIndex("Fight Stats"));
        static_cast<FightStats*>(modules::all()[size_t(moduleIndex("Fight Stats"))])->sample();
        break;
    case 21:
        i18n::setGerman(true);
        static_cast<FightStats*>(modules::all()[size_t(moduleIndex("Fight Stats"))])->sample();
        shotScroll = 760.f;
        break;
    case 22:
        i18n::setGerman(false);
        shotModule("Ping", {{"jitter", true}, {"loss", true}, {"graph", true}, {"always", true}});
        openWindow(moduleIndex("Ping"));
        break;
    case 23: i18n::setGerman(true); break;
    case 24:
        i18n::setGerman(false);
        shotModule("Pop Sound", {{"sound", "crystal"}, {"volume", 60}, {"pitch", 115}, {"vary", 6}});
        static_cast<PopSound*>(modules::all()[size_t(moduleIndex("Pop Sound"))])->page(0);
        openWindow(moduleIndex("Pop Sound"));
        break;
    case 25: i18n::setGerman(true); break;
    case 26: openWindow(moduleIndex("Minimal View Bobbing")); break;
    case 27:
        i18n::setGerman(false);
        shotModule("Pop Sound", {{"othersFought", true}, {"othersSound", "bell"}, {"othersVolume", 45}, {"othersRise", true}});
        static_cast<PopSound*>(modules::all()[size_t(moduleIndex("Pop Sound"))])->page(1);
        openWindow(moduleIndex("Pop Sound"));
        break;
    case 28: i18n::setGerman(true); break;
    case 29:
        i18n::setGerman(false);
        shotModule("Kill Effects", {{"marker", 2}, {"shards", true}, {"rings", true}, {"hearts", true}, {"everyHit", true},
                                    {"hitSoundOn", true}});
        openWindow(moduleIndex("Kill Effects"));
        break;
    case 30: shotScroll = 560.f; break;
    case 31: i18n::setGerman(true); shotScroll = 0.f; break;
    case 32: shotScroll = 1250.f; break;
    case 33:
        i18n::setGerman(false);
        openWindow(nothing);
        ui::toggleMenu(false);
        static_cast<FightStats*>(modules::all()[size_t(moduleIndex("Fight Stats"))])->sample();
        // the tour stops with the menu, so the kill on screen comes now, as the second of a streak
        shotModule("Kill Effects", {{"marker", 2}, {"shards", true}, {"rings", true}, {"hearts", true}});
        for (int i = 0; i < 2; i++) static_cast<KillEffects*>(modules::all()[size_t(moduleIndex("Kill Effects"))])->sample();
        break;
    // the crosshair's page with a few looks, from SHOT_FROM=34
    case 34:
        i18n::setGerman(false);
        if (!ui::menuOpen()) ui::toggleMenu(true);
        shotModule("Custom Crosshair", {{"shape", 5}, {"length", 7}, {"color", 1}, {"second", 4}, {"glow", true}, {"glowSize", 5}, {"glowStrength", 45}});
        openWindow(moduleIndex("Custom Crosshair"));
        shotScroll = 0.f;
        break;
    case 35: shotScroll = 330.f; break;
    case 36: i18n::setGerman(true); shotScroll = 720.f; break;
    case 37:
        shotModule("Custom Crosshair", {{"shape", 14}, {"length", 8}, {"color", 1}, {"centerDot", true}, {"dot", 3}, {"dotOwn", true},
                                        {"dotColor", 5}, {"outlineColor", 10}, {"outlineColorCustom", {280, 60, 40}}});
        shotScroll = 330.f;
        break;
    case 38:
        i18n::setGerman(false);
        shotModule("Custom Crosshair", {{"shape", 0}, {"length", 4}, {"gap", 2}, {"outer", true}, {"outerLength", 3}, {"outerGap", 3},
                                        {"color", 10}, {"colorCustom", {190, 70, 100}}, {"round", 100}});
        shotScroll = 330.f;
        break;
    case 39:
        i18n::setGerman(true);
        shotScroll = 1500.f;
        break;
    case 40: shotModule("Custom Crosshair", {{"shape", 13}, {"length", 9}, {"glow", true}, {"glowOwn", true}, {"glowColor", 7}, {"glowStrength", 60}}); shotScroll = 0.f; break;
    case 41: shotModule("Custom Crosshair", {{"shape", 20}, {"length", 9}, {"color", 2}, {"invert", false}}); break;
    case 42: shotModule("Custom Crosshair", {{"shape", 18}, {"length", 10}, {"gap", 4}, {"thickness", 1}, {"centerDot", true}, {"dot", 1}}); break;
    case 43: shotModule("Custom Crosshair", {{"shape", 22}, {"length", 9}, {"arcCount", 4}, {"color", 3}}); break;
    // the displays' layout and the own colours, from SHOT_FROM=44
    case 44:
        i18n::setGerman(false);
        if (!ui::menuOpen()) ui::toggleMenu(true);
        shotModule("FPS", {{"label", false}});
        shotModule("CPS", {{"labelAt", 2}, {"best", true}});
        shotModule("Ping", {{"labelAt", 1}, {"align", 0}, {"labelHeight", 2}, {"always", true}});
        openWindow(moduleIndex("FPS"));
        shotScroll = 520.f;
        break;
    case 45:
        i18n::setGerman(true);
        shotModule("FPS", {{"labelAt", 3}, {"frameTime", true}, {"color", 3}, {"colorCustom", {160, 60, 100}}});
        shotModule("CPS", {{"labelAt", 0}, {"labelHeight", 0}, {"color", 2}, {"colorCustom", {40, 70, 100}}});
        shotScroll = 330.f;
        break;
    case 46:
        i18n::setGerman(false);
        client::chooseScheme({.accent = scheme::count, .own = 0x7FD1FF});
        openWindow(lookPanel);
        shotScroll = 0.f;
        break;
    case 47:
        shotModule("Item Counter", {{"color", 11}, {"colorCustom", {200, 50, 100}}});
        openWindow(counter);
        shotScroll = 900.f;
        break;
    case 48:
        shotModule("Custom Crosshair", {{"shape", 0}, {"color", 3}, {"outline", true}, {"outlineColor", 10}, {"outlineColorCustom", {200, 70, 60}}});
        openWindow(moduleIndex("Custom Crosshair"));
        break;
    case 49: shotScroll = 1500.f; break;
    // Standalone full-client overview & new modules (SHOT_FROM=50)
    case 50:
        i18n::setGerman(false);
        if (!ui::menuOpen()) ui::toggleMenu(true);
        openWindow(nothing);
        break;
    case 51:
        i18n::setGerman(true);
        openWindow(nothing);
        break;
    case 52:
        i18n::setGerman(false);
        openWindow(moduleIndex("Totem Lock"));
        break;
    case 53:
        i18n::setGerman(true);
        openWindow(moduleIndex("Totem Lock"));
        break;
    case 54:
        i18n::setGerman(false);
        openWindow(moduleIndex("Chat"));
        break;
    case 55:
        i18n::setGerman(true);
        openWindow(moduleIndex("Hurt Color"));
        break;
    case 56:
        i18n::setGerman(false);
        openWindow(moduleIndex("Zoom"));
        break;
    case 57:
        i18n::setGerman(true);
        openWindow(moduleIndex("Motion Blur"));
        break;
    // Module 16 updated settings pages (SHOT_FROM=58)
    case 58:
        i18n::setGerman(true);
        if (!ui::menuOpen()) ui::toggleMenu(true);
        openWindow(moduleIndex("Hurt Color"));
        shotScroll = 0.f;
        break;
    case 59:
        i18n::setGerman(false);
        openWindow(moduleIndex("Hurt Color"));
        shotScroll = 0.f;
        break;
    case 60:
        i18n::setGerman(true);
        openWindow(moduleIndex("Nametag"));
        shotScroll = 0.f;
        break;
    case 61:
        i18n::setGerman(false);
        openWindow(moduleIndex("Nametag"));
        shotScroll = 0.f;
        break;
    case 62:
        i18n::setGerman(true);
        openWindow(moduleIndex("FreeLook"));
        shotScroll = 0.f;
        break;
    case 63:
        i18n::setGerman(false);
        openWindow(moduleIndex("FreeLook"));
        shotScroll = 0.f;
        break;
    case 64:
        i18n::setGerman(true);
        openWindow(moduleIndex("View Model"));
        shotScroll = 0.f;
        break;
    case 65:
        i18n::setGerman(true);
        openWindow(moduleIndex("Item Physics"));
        shotScroll = 0.f;
        break;
    // module24: Minimal View Bobbing's hurt shake and steady FOV, the language row (SHOT_FROM=66)
    case 66:
        i18n::setGerman(false);
        if (!ui::menuOpen()) ui::toggleMenu(true);
        openWindow(moduleIndex("Minimal View Bobbing"));
        shotScroll = 0.f;
        break;
    case 67:
        i18n::setGerman(true);
        openWindow(moduleIndex("Minimal View Bobbing"));
        shotScroll = 0.f;
        break;
    case 68:
        i18n::setGerman(false);
        openWindow(infoPanel);
        shotScroll = 420.f;
        break;
    case 69:
        i18n::setGerman(true);
        openWindow(infoPanel);
        shotScroll = 420.f;
        break;
    // Dynamic Lights with block light (SHOT_FROM=70)
    case 70:
        i18n::setGerman(false);
        if (!ui::menuOpen()) ui::toggleMenu(true);
        openWindow(moduleIndex("Dynamic Lighting"));
        shotScroll = 0.f;
        break;
    case 71:
        i18n::setGerman(true);
        openWindow(moduleIndex("Dynamic Lighting"));
        shotScroll = 0.f;
        break;
    // a wrapped chat message, in the HUD editor (SHOT_FROM=72)
    case 72:
        i18n::setGerman(false);
        shotModule("Chat", {{"textSize", 17}});
        hud::edit(true);
        break;
    default: return;
    }
    logger::info("shot tour step {}", step);
}

}
#endif

void menu(float openAlpha) {
    // the menu starts with its panels alone; the page left open last time faded out with it
    static unsigned seen = 0;
    if (unsigned now = ui::timesOpened(); now != seen) {
        seen = now;
        openWindow(nothing);
    }
#ifdef FACET_SHOTS
    shotTour();
#endif
    float sc = s();
    auto& io = ImGui::GetIO();
    bool see = fadeAsked && !fadeHeld;
    fade = see ? std::max(0.18f, fade - io.DeltaTime / 0.15f) : std::min(1.f, fade + io.DeltaTime / 0.15f);
    fadeAsked = fadeHeld = false;
    theme::openAlpha = openAlpha;
    frost::use();
    readSpots();
    followDrag();
    auto& list = modules::all();
    if (selected >= int(list.size()) || selected < nothing) selected = nothing;
    static int prevSelected = nothing;
    // a key picker of the page that just closed would take the next key typed anywhere, also into the search box
    if (prevSelected != selected) input::captureKey(nullptr);
    if (prevSelected == infoPanel && selected != infoPanel) {
        pickedKey.store(-1);
        keyMessage.clear();
    }
    prevSelected = selected;
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, openAlpha * fade);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.f, 0.f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, {1.f, 1.f});
    shadows = true;
    backdrop();
    // the panels drop in one after another while the menu opens; openAlpha only, so a slider drag never moves them
    float motion = shared.motion ? 1.f : 0.f;
    auto rise = [&](int i) { return std::round((1.f - openAlpha) * (10.f + 5.f * float(i)) * sc * motion); };
    facetPanel(rise(0));
    for (int c = 0; c < categoryCount; c++) categoryPanel(c, rise(c + 1));
    moduleWindow();
    tour::draw();
    drawSparks();
    shadows = false;
    ImGui::PopStyleVar(4);
}

}

static const i18n::Entry german[] = {
    {"Clear search and filters", "Suche und Filter zur\u00fccksetzen"},
    {"N/A", "N. v."},
    {"All", "Alle"},
    {"Unavailable modules", "Nicht verf\u00fcgbare Module"},
    {"Remember values", "Werte merken"},
    {"Replace saved values?", "Werte ersetzen?"},
    {"Restore values", "Wiederherstellen"},
    {"Saves settings for this module only. Its switch and toggle key stay unchanged.",
     "Speichert nur die Einstellungen dieses Moduls. Schalter und Umschalttaste bleiben gleich."},
    {"Swaps current and saved settings. Press again to undo.",
     "Tauscht aktuelle und gemerkte Werte. Erneut klicken macht das r\u00fcckg\u00e4ngig."},
    {"Frame and input timings", "Bild- und Eingabezeiten"},
    {"Hide details", "Ausblenden"},
    {"Show details", "Anzeigen"},
    {"Waiting for the first full minute of frames.", "Warte auf die erste volle Minute mit Bilddaten."},
    {"Last complete minute", "Letzte volle Minute"},
    {"Frames over 12 ms", "Bilder \u00fcber 12 ms"},
    {"Frames with mouse input", "Bilder mit Mausdaten"},
    {"Mouse read to Present", "Mausabfrage bis Present"},
    {"Mouse read to handover", "Mausabfrage bis Bild\u00fcbergabe"},
    {"Average from the last mouse read. Display latency is not included.",
     "Mittelwert ab der letzten Mausabfrage. Die Verz\u00f6gerung des Monitors ist nicht enthalten."},
    {"No mouse samples in this minute.", "Keine Mausdaten in dieser Minute."},
    {"Hex code", "Hex-Code"},
    {"Custom color", "Eigene Farbe"},
    {"Custom", "Eigene"},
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
    {"Both apply at once. With VSync off and improved input response on, the game's own VSync stays on and Facet sends every frame without sync, so the game keeps its input response. Without Facet the game then runs with VSync.",
     "Beides gilt sofort. Mit VSync aus und Eingabereaktion an bleibt das Spiel-VSync eingeschaltet und Facet schickt jedes Bild ohne Sync raus, damit das Spiel seine Eingabereaktion behält. Ohne Facet läuft das Spiel dann mit VSync."},
    {"Leave OderSo's VSync buttons alone, Facet handles VSync.", "Lass OderSos VSync-Knöpfe in Ruhe, Facet regelt VSync."},
    {"Turn off Flarial's V-SYNC Disabler, Facet handles VSync.", "Schalte Flarials V-SYNC Disabler aus, Facet regelt VSync."},
    {"{} leads VSync, input response and the field of view. To set them here, switch Camera & input to Facet in the loader.",
     "{} führt VSync, Eingabereaktion und Sichtfeld. Um sie hier einzustellen, stell im Loader Kamera & Eingabe auf Facet."},
    {"Main client", "Main-Client"},
    {"Camera & input", "Kamera & Eingabe"},
    {"none", "keiner"},
    {"Live session", "Live-Werte"},
    {"Crystal", "Crystal"},
    {"Totem", "Totem"},
    {"Combat", "Kampf"},
    {"Visual", "Optik"},
    {"HUD", "HUD"},
    {"Utility", "Extras"},
    {"Menu", "Menü"},
    {"Enabled", "An"},
    {"Disabled", "Aus"},
    {"Not available on this Minecraft version.", "Auf dieser Minecraft-Version nicht verfügbar."},
    {"n/a", "n. v."},
    {"Search modules …", "Module suchen …"},
    {"Left click", "Linksklick"},
    {"toggle", "an/aus"},
    {"Right click", "Rechtsklick"},
    {"settings", "Einstellungen"},
    {"Drag", "Ziehen"},
    {"move panels", "Fenster verschieben"},
    {"close", "schließen"},
    {"Loaded", "Geladen"},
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
    {"Flarial already uses this key.", "Diese Taste nutzt schon Flarial."},
    {"You need this key in the game.", "Diese Taste brauchst du im Spiel."},
    {"Ctrl+End unloads Facet, so End can't open the menu.", "Strg+Ende entlädt Facet, deshalb kann Ende nicht das Menü öffnen."},
    {"Not available", "Nicht verfügbar"},
    {"Info & Key", "Info & Taste"},
    {"A signature is missing on this Minecraft version, so the module is off. A Facet update brings it back.",
     "Auf dieser Minecraft-Version fehlt eine Signatur, deshalb ist das Modul aus. Ein Update von Facet bringt es zurück."},
    {"Facet runs next to {}, takes none of its keys and only reads the game itself.",
     "Facet läuft neben {}, nimmt keine von dessen Tasten und liest nur das Spiel selbst."},
    {"Facet runs on its own and only reads the game itself. If you play with a main client, pick it in the loader.",
     "Facet läuft für sich und liest nur das Spiel selbst. Spielst du mit einem Main-Client, wähl ihn im Loader aus."},
    {"unknown", "unbekannt"},
    {"{} of {} found", "{} von {} gefunden"},
    {"{} of {} found (from {})", "{} von {} gefunden (Stand {})"},
    {"Signatures", "Signaturen"},
    {"Input", "Eingabe"},
    {"GameInput, blocked in the menu", "GameInput, im Menü gesperrt"},
    {"Window messages", "Fenster-Nachrichten"},
    {"{:.2f} ms per frame", "{:.2f} ms pro Bild"},
    {"Language", "Sprache"},
    {"Automatic", "Automatisch"},
    {"Detected language: {}", "Erkannte Sprache: {}"},
    {"Automatic reads the Minecraft language, then the Windows language.",
     "Automatisch liest die Minecraft-Sprache, dann die Windows-Sprache."},
    {"Press a key …", "Taste drücken …"},
    {"Menu key", "Menü-Taste"},
    {"Panel positions", "Fensterpositionen"},
    {"Reset", "Zurücksetzen"},
    {"Reset all", "Alles zurücksetzen"},
    {"Reset everything?", "Wirklich alles zurücksetzen?"},
    {"Undo reset", "Rückgängig"},
    {"Brings back the settings from before the reset.", "Holt die Einstellungen von vor dem Zurücksetzen zurück."},
    {"Puts every setting of this module back to its default. Its switch and toggle key stay.",
     "Setzt alle Einstellungen dieses Moduls auf Standard zurück. Schalter und Taste bleiben."},
    {"Look", "Aussehen"},
    {"How the menu looks and moves. The accent and the animations go for the loader too, and nothing here costs anything while the menu is closed.",
     "Wie das Menü aussieht und sich bewegt. Akzentfarbe und Animationen gelten auch im Loader, und nichts hier kostet etwas, solange das Menü zu ist."},
    {"Accent", "Akzentfarbe"},
    {"Pink", "Rosa"},
    {"Violet", "Violett"},
    {"Blue", "Blau"},
    {"Mint", "Minze"},
    {"Coral", "Koralle"},
    {"Silver", "Silber"},
    {"Rainbow", "Regenbogen"},
    {"Headers, switches and sliders take the accent, and so does the loader. The rainbow runs through every colour, each panel a little ahead of the last.",
     "Kopfzeilen, Schalter und Regler nehmen die Akzentfarbe an, der Loader auch. Der Regenbogen läuft durch alle Farben, jedes Fenster ein Stück vor dem letzten."},
    {"Glass", "Glas"},
    {"See-through", "Durchsicht"},
    {"Darken the world", "Welt abdunkeln"},
    {"Frosted glass", "Milchglas"},
    {"Lets the game show through the panels and behind them. Frosted glass blurs it, and over a bright world the panels let less through on their own, so text stays readable.",
     "Lässt das Spiel durch die Fenster und hinter ihnen durchscheinen. Milchglas zeichnet es weich, und über einer hellen Welt lassen die Fenster von selbst weniger durch, damit Text lesbar bleibt."},
    {"Feel", "Verhalten"},
    {"Animations", "Animationen"},
    {"Panels snap together", "Fenster rasten aneinander ein"},
    {"Mouse hints along the bottom", "Maus-Hinweise am unteren Rand"},
    {"Accent, glass and feel", "Farbe, Glas und Verhalten"},
    {"Defaults", "Standard"},
    {"Ctrl+End works in game too", "Strg+Ende geht auch im Spiel"},
    {"Menu tour", "Menü-Tour"},
    {"Show again", "Nochmal zeigen"},
    {"Profiles", "Profile"},
    {"Every module's settings and switch in one go: keep a few under their own names, or share them as a code.",
     "Alle Moduleinstellungen und Schalter auf einmal: Speichere ein paar unter eigenem Namen oder teile sie als Code."},
    {"Share", "Teilen"},
    {"A code holds every module's settings and which ones are on. Your keys stay out. Send it to a friend, or paste one you got.",
     "Ein Code enthält die Einstellungen aller Module und welche an sind. Deine Tasten bleiben draußen. Schick ihn einem Freund oder füge einen ein, den du bekommen hast."},
    {"Copy code", "Code kopieren"},
    {"Paste code", "Code einfügen"},
    {"Your code is on the clipboard.", "Dein Code ist in der Zwischenablage."},
    {"The clipboard holds no Facet code. A code starts with FACET1-.", "In der Zwischenablage ist kein Facet-Code. Ein Code beginnt mit FACET1-."},
    {"This code is damaged. Copy it again, all of it.", "Dieser Code ist beschädigt. Kopiere ihn nochmal, komplett."},
    {"This code is from another Facet version or has no module Facet knows.",
     "Dieser Code ist von einer anderen Facet-Version oder enthält kein Modul, das Facet kennt."},
    {"This code sets {} modules: {}.", "Dieser Code stellt {} Module ein: {}."},
    {"Apply", "Übernehmen"},
    {"Cancel", "Abbrechen"},
    {"Applied. Your keys stayed as they were.", "Übernommen. Deine Tasten sind geblieben, wie sie waren."},
    {"Saved", "Gespeichert"},
    {"Name, e.g. Practice", "Name, z. B. Training"},
    {"Save", "Speichern"},
    {"Replace", "Ersetzen"},
    {"Use letters, digits, spaces, - and _, at most 24.", "Nimm Buchstaben, Ziffern, Leerzeichen, - und _, höchstens 24."},
    {"Saved as {}.", "Gespeichert als {}."},
    {"The profile could not be saved.", "Das Profil konnte nicht gespeichert werden."},
    {"No profiles yet. A profile keeps your keys too, so you can switch between setups in one click.",
     "Noch keine Profile. Ein Profil merkt sich auch deine Tasten, so wechselst du mit einem Klick zwischen deinen Setups."},
    {"Load", "Laden"},
    {"Code", "Code"},
    {"Remove", "Löschen"},
    {"Sure?", "Sicher?"},
    {"Loaded {}.", "{} geladen."},
    {"This profile could not be read.", "Dieses Profil konnte nicht gelesen werden."},
    {"The code of {} is on the clipboard.", "Der Code von {} ist in der Zwischenablage."},
    {"Deleted {}.", "{} gelöscht."},
    {"Unload Facet", "Facet entladen"},
};
static const i18n::Table table(german);
