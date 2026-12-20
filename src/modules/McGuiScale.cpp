#include "McGuiScale.hpp"
#include "core/Lang.hpp"
#include "game/Gui.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr const char* presets[] = {"1.0×", "1.5×", "2.0×", "2.5×", "3.0×", "4.0×"};
constexpr float presetVals[] = {1.f, 1.5f, 2.f, 2.5f, 3.f, 4.f};
}

McGuiScale::McGuiScale()
    : Module("MC GUI Scale",
             "Scales Minecraft's own HUD, hotbar, inventory and menus freely from 0.5× to 6.0×, far finer than "
             "Minecraft's -1 / 0 GUI scale steps. Updates live without restarting.") {
    present("MC GUI Scale", "Utility", "scale", "Scale Minecraft's hotbar and menus cleanly.");
}

bool McGuiScale::available() const { return gui::overrideAvailable(); }

void McGuiScale::sync() { gui::setScaleOverride(active(), scale_.load(std::memory_order_relaxed)); }

void McGuiScale::readSettings() {
    scale_ = std::clamp(setting("scale", 2.f), 0.5f, 6.f);
    sync();
}

void McGuiScale::onEnable() { sync(); }
void McGuiScale::onDisable() { gui::setScaleOverride(false, scale_.load(std::memory_order_relaxed)); }

void McGuiScale::drawSettings() {
    float v = scale_;
    bool changed = theme::sliderf("Minecraft GUI scale", &v, 0.5f, 6.f, 0.25f, 2.f, "%.2f×");
    int picked = -1;
    for (int i = 0; i < int(std::size(presetVals)); i++)
        if (std::fabs(v - presetVals[i]) < 0.01f) picked = i;
    if (theme::chips("guiPresets", presets, picked)) {
        v = presetVals[picked];
        changed = true;
    }
    theme::hint("Shrinks your hotbar, hearts and container windows cleanly without affecting Facet's own menu.");
    if (!changed) return;
    scale_ = v;
    settings()["scale"] = v;
    saved();
    sync();
}

static const i18n::Entry german[] = {
    {"Scale Minecraft's hotbar and menus cleanly.", "Verkleinert oder vergrößert Hotbar und Minecraft-Menüs."},
    {"Scales Minecraft's own HUD, hotbar, inventory and menus freely from 0.5× to 6.0×, far finer than "
     "Minecraft's -1 / 0 GUI scale steps. Updates live without restarting.",
     "Skaliert Minecrafts eigene Hotbar, Herzen, Inventare und Menüs stufenlos von 0,5× bis 6,0× – viel feiner als "
     "Minecrafts eigene GUI-Skala. Wirkt sofort ohne Neustart."},
    {"Minecraft GUI scale", "Minecraft-GUI-Größe"},
    {"Shrinks your hotbar, hearts and container windows cleanly without affecting Facet's own menu.",
     "Verkleinert Hotbar, Herzen und Inventarfenster, ohne Facets eigenes Menü zu verändern."},
};
static const i18n::Table table(german);
