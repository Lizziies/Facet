#pragma once

#include <imgui.h>

#include <span>
#include <string>

namespace theme {

void load(float scale);
// decodes the embedded hero banner on Facet's boot thread so the first menu open does not stall rendering
void preloadHero();

struct Swatch {
    const char* name;
    unsigned rgb;
};

ImFont* regular();
ImFont* bold();

ImU32 rgba(unsigned rgb, float alpha);

ImU32 accent(float alpha);
// a lighter tint of the same pink, for hover states
ImU32 accent2(float alpha);
ImU32 panel(float alpha);
ImU32 raised(float alpha);
ImU32 line(float alpha);
ImU32 text(float alpha);
ImU32 muted(float alpha);
ImU32 amber(float alpha);
ImU32 good(float alpha);
ImU32 bad(float alpha);

// Labels and texts below are English. The widgets translate them while drawing, so a label that doubles as the
// ImGui id stays the same id in both languages.
bool toggle(const char* id, bool on, bool usable);
// a label with a switch on the right
bool toggleRow(const char* label, bool on, bool usable = true);
// pill chips in a row that wraps at the edge, one of them picked; true when another one was picked (-1: none, so
// they work as buttons)
bool chips(const char* id, std::span<const char* const> labels, int& picked);
// colour dots in a row, their names as tooltips; dimmed while the thing they colour is off
bool swatches(const char* id, std::span<const Swatch> colors, int& picked, bool lit = true);
bool slider(const char* label, int* value, int min, int max, const char* format);
// snaps to step, a double click puts it back to reset; while dragged the menu turns see-through so the game shows
bool sliderf(const char* label, float* value, float min, float max, float step, float reset, const char* format);
// for a page whose sliders change nothing visible in the game: keeps the menu solid while one is dragged
void holdSolid();
bool button(const char* label);
ImVec2 buttonSize(const char* shown);
// a label on the left of a row as tall as `height`, for buttons placed on its right
void rowLabel(const char* label, float height);
void hint(const char* text);
void warning(const char* text);
void stat(const char* label, const std::string& value, ImU32 color = 0);
void heading(const char* text);

// the Right Shift menu; alpha runs from 0 to 1 while it opens
void menu(float alpha);
// frees the menu's own textures before the ImGui context goes
void unload();
// a quiet pill at the top of the screen
void notice(const char* text);
// an item icon at any size with its pixels kept sharp
void pixelImage(ImDrawList* d, ImTextureID texture, ImVec2 a, ImVec2 b, float alpha = 1.f);
// the card after injecting: the wordmark, "loaded" and the menu key; left runs from 1 to 0 while it stays up
void welcome(float alpha, float left);

}
