#pragma once

#include <imgui.h>
#include <json.hpp>

#include <span>
#include <string>
#include <string_view>

class Module;

namespace theme {

// reads the system fonts that cover letters Facet's own fonts lack; on Facet's boot thread, before the overlay
void prefetchFonts();
void load(float scale);
// the accent colours for this frame, before anything draws
void frame();

struct Swatch {
    const char* name;
    unsigned rgb;
    bool own = false;
};

// A colour of the player's own: hue in degrees, saturation and brightness in percent. Kept as [h, s, v] under its key.
struct Own {
    float h = 330.f, s = 45.f, v = 100.f;
    bool operator==(const Own&) const = default;
    unsigned rgb() const;
    static Own of(unsigned rgb);
    void load(const nlohmann::json& settings, const char* key);
    void store(nlohmann::json& settings, const char* key) const;
};

ImFont* regular();
ImFont* bold();
// JetBrains Mono, for numbers whose width must not change while they count
ImFont* mono();

ImU32 rgba(unsigned rgb, float alpha);

ImU32 accent(float alpha);
// a lighter tint of the accent the player picked, for hover states and values
ImU32 accent2(float alpha);
ImU32 panel(float alpha);
ImU32 raised(float alpha);
ImU32 line(float alpha);
ImU32 text(float alpha);
ImU32 muted(float alpha);
ImU32 amber(float alpha);
ImU32 good(float alpha);
ImU32 bad(float alpha);
// the theme's rounding for small shapes such as previews and tiles; the menu is square, like the game
float corner();

// a key's name as the menu shows it, in the current language
std::string keyName(int vk);
// why a key can't be bound (OderSo's keys, the game's own, End), or nullptr; English, for i18n::tr
const char* keyConflict(int vk);

// Labels and texts below are English. The widgets translate them while drawing, so a label that doubles as the
// ImGui id stays the same id in both languages.
bool toggle(const char* id, bool on, bool usable);
// a label with a switch on the right
bool toggleRow(const char* label, bool on, bool usable = true);
// square chips in a row that wraps at the edge, one of them picked; true when another one was picked (-1: none, so
// they work as buttons)
bool chips(const char* id, std::span<const char* const> labels, int& picked);
// colour blocks in a row, their names as tooltips; dimmed while the thing they colour is off
bool swatches(const char* id, std::span<const Swatch> colors, int& picked, bool lit = true);
// a colour of the player's own: a saturation and brightness field, a hue bar and a hex code field that folds open
// under the swatches; hue in degrees, saturation and brightness in percent
bool colorEdit(const char* id, float& hue, float& saturation, float& brightness);
// Swatches with the player's own colour after them ("Custom color", `picked` == colors.size()) and its picker under the
// row while it is picked. A colour of one's own that was never changed starts from the one picked before.
bool ownSwatches(const char* id, std::span<const Swatch> colors, int& picked, Own& own, bool lit = true);
// the same after a row of chips: the last chip is the own colour
bool ownChips(const char* id, std::span<const char* const> labels, int& picked, Own& own);
// with `seeThrough`, the menu turns see-through while it is dragged, for a value that changes something on screen
bool slider(const char* label, int* value, int min, int max, const char* format, bool seeThrough = false);
// snaps to step, a double click puts it back to reset; while dragged the menu turns see-through so the game shows
bool sliderf(const char* label, float* value, float min, float max, float step, float reset, const char* format);
// for a page whose sliders change nothing visible in the game: keeps the menu solid while one is dragged
void holdSolid();
bool button(const char* label);
ImVec2 buttonSize(const char* shown);
// a label on the left of a row as tall as `height`, for buttons placed on its right
void rowLabel(const char* label, float height);
// the menu's tooltip card: tooltip() for the last item after a short hover, tip() at once for a spot hovered by hand
void tooltip(const char* text);
void tip(const char* text);
// the same card with its edge and text in a colour, for a colour's name
void tip(const char* text, unsigned tint);
void hint(const char* text);
void warning(const char* text);
void stat(const char* label, const std::string& value, ImU32 color = 0);
void heading(const char* text);

// the Right Shift menu; alpha runs from 0 to 1 while it opens
void menu(float alpha);
// a solid panel like the menu's with `title`, already translated, in its header; returns the top of its body
float card(ImDrawList* d, ImVec2 a, ImVec2 b, const char* title);
float cardHeader();
// opens a module's window in the menu
void show(const Module* m);

// For pages drawn outside this file (ui/ProfilePage), in the menu's own look.
bool buttonRow(const char* label, const char* action);
// text with the menu's drop shadow; a room above 0 cuts it with an ellipsis
void write(ImDrawList* d, ImFont* f, float size, ImVec2 p, ImU32 c, std::string_view text, float room = 0.f);
// running text at the cursor, wrapped to the page, at the size of a hint
void lines(std::string_view text, ImU32 c);
struct Typed {
    bool changed = false, entered = false;
};
// the menu's text field at the cursor
Typed field(const char* id, char* buf, size_t size, const char* hint, float width);
// a few accent pixels fly off the rect, like off a module that turns on
void flyOff(ImVec2 a, ImVec2 b);
// the Look page and the accent as a profile keeps them ("accent", "rainbow", "motion", "glass", "dim", "frost", "snap",
// "hints"), and taking them from one
nlohmann::json lookState();
void setLook(const nlohmann::json& look);

// For the tour (ui/Tour). The categories in the order of their panels; where a panel ("Facet", a category or
// "Window") or a module's row was drawn this frame or the last; and what the window shows.
std::span<const char* const> categoryNames();
bool panelRect(std::string_view key, ImVec2& a, ImVec2& b);
bool rowRect(const Module* m, ImVec2& a, ImVec2& b);
// on and switchable here: its hooks are in and the main client does not lead what it changes
bool moduleUsable(const Module* m);
enum class Page { none, info, look };
void showPage(Page page);
void clearSearch();
// the deep shade of the accent the panel headers use
ImU32 headerShade(float alpha);
// a quiet pill at the top of the screen
void notice(const char* text);
// an item icon at any size with its pixels kept sharp
void pixelImage(ImDrawList* d, ImTextureID texture, ImVec2 a, ImVec2 b, float alpha = 1.f);
// a solid card like the one after injecting, for cards outside the menu: edge, hard shadow and a dark header whose
// bottom line runs out from the right while `left` goes from 1 to 0
void card(ImDrawList* d, ImVec2 a, ImVec2 b, float header, float left);
// the card after injecting: the wordmark, "loaded" and the menu key; left runs from 1 to 0 while it stays up, since
// counts the seconds from its first frame
void welcome(float alpha, float left, float since);

}
