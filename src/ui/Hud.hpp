#pragma once

#include <imgui.h>
#include <json.hpp>

#include <atomic>
#include <functional>

// Pills that can be dragged anywhere on screen in the HUD editor and drawn see-through. Until a pill is moved, its
// module puts it at its own spot next to the crosshair.
namespace hud {

struct Place {
    // the pill's centre as a share of the screen, below 0 while it sits at its module's own spot
    std::atomic<float> x{-1.f}, y{-1.f};
    std::atomic<float> opacity{1.f};

    bool moved() const { return x >= 0.f && y >= 0.f; }
    void load(const nlohmann::json& settings);
    void store(nlohmann::json& settings) const;
    // top-left of a pill this size: where it was dragged, kept on screen, or `fallback`
    ImVec2 at(ImVec2 size, ImVec2 fallback) const;
};

struct Pill {
    // the module's English name, the same text as on its menu page
    const char* name;
    Place* place;
    // available on this game version; pills of grey modules stay out of the editor
    std::function<bool()> usable;
    std::function<bool()> on;
    std::function<float()> scale;
    std::function<ImVec2(float k)> size;
    std::function<ImVec2(ImVec2 size)> fallback;
    // a sample of the pill, as the editor shows it
    std::function<void(ImDrawList*, ImVec2 at, float k, float alpha)> paint;
    std::function<void()> saved;
};

void add(Pill pill);

bool editing();
void edit(bool on);
// the editor over the whole screen, in place of the menu
void frame();

// scales the alpha of everything drawn into `d` since vertex `from`, for a see-through pill
void dim(ImDrawList* d, int from, float opacity);

// the rows for a module page: opacity, and a button that opens the editor; true when something changed
bool settings(Place& place);

}
