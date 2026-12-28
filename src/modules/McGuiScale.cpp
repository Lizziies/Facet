#include "McGuiScale.hpp"
#include "Scene.hpp"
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
             "Sizes Minecraft's own hotbar, hearts, inventory and menus, live and in much finer steps than Minecraft does. "
             "Facet's menu stays as it is.") {
    present("MC GUI Scale", "Utility", "scale", "A bigger or smaller hotbar.");
}

bool McGuiScale::available() const { return gui::overrideAvailable(); }

void McGuiScale::sync() { gui::setScaleOverride(active(), scale_.load(std::memory_order_relaxed)); }

void McGuiScale::readSettings() {
    scale_ = std::clamp(setting("scale", 2.f), 0.5f, 6.f);
    sync();
}

void McGuiScale::onEnable() { sync(); }
void McGuiScale::onDisable() { gui::setScaleOverride(false, scale_.load(std::memory_order_relaxed)); }

// the hotbar on a 1080p screen, as large as it would be there
void McGuiScale::preview() {
    const auto [d, a, b, unit, seen, held, clicked] = scene::canvas(0.42f);
    if (!seen) return;
    scene::land(d, a, b, {0.5f, 1.f});
    d->PushClipRect(a, b, true);
    const float px = scale_ * (b.x - a.x) / 1920.f, side = 20.f * px, left = (a.x + b.x) * 0.5f - side * 4.5f, top = b.y - 22.f * px;
    d->AddRectFilled({left - px, top - px}, {left + side * 9.f + px, b.y - px}, IM_COL32(16, 14, 20, 200));
    for (int i = 0; i < 9; i++) {
        const ImVec2 p{left + side * float(i), top};
        d->AddRect({p.x + px, p.y + px}, {p.x + side - px, p.y + side - px}, IM_COL32(120, 118, 128, 200), 0.f, 0, std::max(1.f, px));
    }
    d->AddRect({left - px * 2.f, top - px * 2.f}, {left + side + px * 2.f, top + side + px}, IM_COL32(236, 234, 240, 255), 0.f, 0, std::max(1.f, px * 2.f));
    for (int i = 0; i < 10; i++) {
        // hearts left, hunger right, each eight pixels apart
        const float y = top - 14.f * px, x = left + 8.f * px * float(i), far = left + side * 9.f - 8.f * px * float(i + 1);
        d->AddRectFilled({x + px, y}, {x + 7.f * px, y + 5.f * px}, IM_COL32(214, 44, 48, 255));
        d->AddRectFilled({x + 2.f * px, y + 5.f * px}, {x + 6.f * px, y + 7.f * px}, IM_COL32(170, 30, 36, 255));
        d->AddRectFilled({far + px, y + px}, {far + 6.f * px, y + 6.f * px}, IM_COL32(166, 108, 54, 255));
    }
    d->PopClipRect();
}

void McGuiScale::drawSettings() {
    preview();
    float v = scale_;
    bool changed = theme::sliderf("Minecraft GUI scale", &v, 0.5f, 6.f, 0.05f, 2.f, "%.2f×");
    int picked = -1;
    for (int i = 0; i < int(std::size(presetVals)); i++)
        if (std::fabs(v - presetVals[i]) < 0.01f) picked = i;
    if (theme::chips("guiPresets", presets, picked)) {
        v = presetVals[picked];
        changed = true;
    }
    theme::hint("Whole numbers look sharpest.");
    theme::hint("It counts while you play. Minecraft's start menu keeps its own size.");
    if (!changed) return;
    scale_ = v;
    settings()["scale"] = v;
    saved();
    sync();
}

static const i18n::Entry german[] = {
    {"A bigger or smaller hotbar.", "Hotbar und Menüs größer, kleiner."},
    {"Minecraft GUI scale", "Minecraft-GUI-Größe"},
    {"Sizes Minecraft's own hotbar, hearts, inventory and menus, live and in much finer steps than Minecraft does. Facet's "
     "menu stays as it is.",
     "Ändert die Größe von Minecrafts Hotbar, Herzen, Inventar und Menüs, sofort und viel feiner als Minecraft selbst. Facets "
     "Menü bleibt, wie es ist."},
    {"Whole numbers look sharpest.", "Ganze Zahlen sehen am schärfsten aus."},
    {"It counts while you play. Minecraft's start menu keeps its own size.",
     "Gilt, während du spielst. Minecrafts Startmenü behält seine eigene Größe."},
};
static const i18n::Table table(german);
