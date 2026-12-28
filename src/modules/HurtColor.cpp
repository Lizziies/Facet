#include "HurtColor.hpp"
#include "Scene.hpp"
#include "core/Lang.hpp"
#include "game/RenderHooks.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr theme::Swatch hcPalette[] = {
    {"Strong pink", 0xF850F8}, {"Pink", 0xF28DB2}, {"Purple", 0xB79CFF}, {"Cyan", 0x5CE1E6},
    {"Mint", 0x7FE8C3},        {"Gold", 0xFFD27A}, {"Red", 0xFF3344},    {"White", 0xFFFFFF},
};
constexpr int ownAt = int(std::size(hcPalette));
constexpr const char* targetLabels[] = {"All", "Enemies only", "Only me"};
}

HurtColor::HurtColor()
    : Module("Hurt Color",
             "Players and mobs flash in your own color when they take damage, as strong as you like.") {
    present("Hurt Color", "Combat", "hurt", "Your own color for hits.");
}

bool HurtColor::available() const { return renderhooks::hurtColorAvailable(); }

ImVec4 HurtColor::color() const {
    return scene::color(swatch_ < ownAt ? hcPalette[swatch_].rgb : own_.rgb(), float(opacity_) / 100.f);
}

void HurtColor::sync() {
    const auto [r, g, b, a] = color();
    renderhooks::setHurtColor({active(), rainbow_.load(), r, g, b, a, target_.load(), float(speed_) / 100.f});
}

void HurtColor::readSettings() {
    swatch_ = std::clamp(setting("swatch", 0), 0, ownAt);
    rainbow_ = setting("rainbow", false);
    speed_ = std::clamp(setting("rainbowSpeed", 100), 25, 300);
    opacity_ = std::clamp(setting("opacity", 80), 15, 100);
    target_ = std::clamp(setting("target", 0), 0, 2);
    ownColor(own_, "swatchCustom", {300.f, 68.f, 97.f});
    sync();
}

void HurtColor::onEnable() { sync(); }
void HurtColor::onDisable() { sync(); }

void HurtColor::preview() {
    scene::Shot s;
    s.hand = scene::Hand::none;
    s.self = true;
    s.flash = s.ownFlash = 1.f;
    scene::Look vanilla, mine;
    vanilla.fov = mine.fov = 60.f;
    ImVec4 c = color();
    if (rainbow_) c = scene::rainbow(float(speed_) / 100.f, c.w);
    if (target_ != 2) mine.flash = c;
    if (target_ != 1) mine.ownFlash = c;
    scene::pair(s, vanilla, s, mine);
}

void HurtColor::drawSettings() {
    preview();
    flag("Rainbow", rainbow_, "rainbow");
    if (rainbow_) number("Rainbow speed", speed_, "rainbowSpeed", 25, 300, "%d %%");
    else tint("Color", "swatch", hcPalette, swatch_, own_);
    number("Intensity", opacity_, "opacity", 15, 100, "%d %%");
    pick("Who", "target", targetLabels, target_);
}

static const i18n::Entry german[] = {
    {"Your own color for hits.", "Eigene Farbe für Treffer."},
    {"All", "Alle"},
    {"Enemies only", "Nur Gegner"},
    {"Only me", "Nur ich"},
    {"Facet Pink", "Facet-Rosa"},
    {"Intensity", "Stärke"},
    {"Players and mobs flash in your own color when they take damage, as strong as you like.",
     "Spieler und Mobs leuchten in deiner eigenen Farbe auf, wenn sie Schaden bekommen, so stark du willst."},
    {"Who", "Wer"},
    {"Strong pink", "Kräftiges Rosa"},
};
static const i18n::Table table(german);
