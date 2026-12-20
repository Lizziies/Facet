#pragma once

#include <imgui.h>
#include <json.hpp>

#include <atomic>
#include <functional>

class Module;

// Displays that can be dragged and resized anywhere on screen in the HUD editor and drawn see-through. Until a display
// is moved, its module puts it at its own spot.
namespace hud {

// Which kinds of text an overlay draws. Number size and letter size controls are only shown when they can have an effect.
enum TextKinds : unsigned char { NoText = 0, HasNumbers = 1, HasText = 2, HasBoth = HasNumbers | HasText };

struct Place {
    Place(int smallest, int largest, TextKinds kinds = HasBoth) : minSize(smallest), maxSize(largest), kinds(kinds) {}

    // the display's centre as a share of the screen, below 0 while it sits at its module's own spot
    std::atomic<float> x{-1.f}, y{-1.f};
    std::atomic<float> opacity{1.f};
    // percent of the menu's scale
    std::atomic<int> size{100};
    // separate size of numbers and letters, percent of the display's own scale (60..160)
    std::atomic<int> numberScale{100}, textScale{100};
    // false by default: hides the overlay on Minecraft menus (title screen, pause, settings, inventory)
    std::atomic<bool> showInMenus{false};
    // how long a Minecraft screen shows before the overlay goes, 0 to 1000 ms; 0 also counts Esc pressed while playing
    std::atomic<int> hideDelayMs{0};
    const int minSize, maxSize;
    const TextKinds kinds;

    bool moved() const { return x >= 0.f && y >= 0.f; }
    // true while this overlay may draw on the current screen (always true in gameplay and in Facet's menu)
    bool visible() const;
    // the menu's scale times the display's size
    float scale() const;
    // percent multipliers for numbers and letters (1 = 100 %)
    float numberMul() const { return float(numberScale.load(std::memory_order_relaxed)) / 100.f; }
    float textMul() const { return float(textScale.load(std::memory_order_relaxed)) / 100.f; }
    // the menu's scale times the display's size and the number or letter size
    float numberFactor() const { return scale() * numberMul(); }
    float textFactor() const { return scale() * textMul(); }
    float numberSize(float base) const { return base * numberFactor(); }
    float textSize(float base) const { return base * textFactor(); }
    void load(const nlohmann::json& settings);
    void store(nlohmann::json& settings) const;
    // top-left of a display this size: where it was dragged, kept on screen, or `fallback`
    ImVec2 at(ImVec2 size, ImVec2 fallback) const;
};

struct Pill {
    Module* module;
    Place* place;
    std::function<ImVec2(float k)> size;
    std::function<ImVec2(ImVec2 size)> fallback;
    // a sample of the display, as the editor and the menu's live preview show it
    std::function<void(ImDrawList*, ImVec2 at, float k, float alpha)> paint;
};

void add(Pill pill);
// true when the module has a display, whose spot (hudX, hudY in its settings) the editor moves
bool has(const Module* m);

bool editing();
void edit(bool on);
// the editor over the whole screen in place of the menu, or the display a slider in the menu is changing
void frame();
// the module whose live drawing the frame's preview stands in for, or nullptr
const Module* previewing();

// scales the alpha of everything drawn into `d` since vertex `from`, for a see-through display
void dim(ImDrawList* d, int from, float opacity);

// Size, Opacity and Position rows for a module page; they save by themselves
void settings(Place& place);
// a slider that changes how the display looks: while it is dragged the menu turns see-through and the display shows at
// its spot on screen
bool slider(Place& place, const char* label, int* value, int min, int max, const char* format);

}
