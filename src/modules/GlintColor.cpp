#include "GlintColor.hpp"
#include "Scene.hpp"
#include "core/Lang.hpp"
#include "game/RenderHooks.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr theme::Swatch glPalette[] = {
    {"Pink", 0xF28DB2}, {"Purple", 0xB79CFF}, {"Cyan", 0x5CE1E6}, {"Mint", 0x7FE8C3},
    {"Gold", 0xFFD27A}, {"Red", 0xFF5A6E},    {"White", 0xFFFFFF},
};
constexpr int ownAt = int(std::size(glPalette));
} // namespace

GlintColor::GlintColor()
    : Module("Glint Color",
             "Gives the shimmer on enchanted armor and tools your own color, or hides it.") {
    present("Glint Color", "Visual", "glint", "Your own enchantment glint.");
}

bool GlintColor::available() const { return renderhooks::glintAvailable(); }

ImVec4 GlintColor::color() const {
    return scene::color(swatch_ < ownAt ? glPalette[swatch_].rgb : own_.rgb(), float(opacity_) / 100.f);
}

void GlintColor::sync() {
    const auto [r, g, b, a] = color();
    renderhooks::GlintCfg cfg;
    cfg.enabled = active();
    cfg.rainbow = rainbow_.load();
    cfg.r = r;
    cfg.g = g;
    cfg.b = b;
    cfg.a = a;
    cfg.strength = float(strength_.load()) / 100.f;
    cfg.rainbowSpeed = float(rainbowSpeed_.load()) / 100.f;
    cfg.pulse = pulse_.load();
    cfg.pulseSpeed = float(pulseSpeed_.load()) / 100.f;
    renderhooks::setGlintColor(cfg);
}

void GlintColor::readSettings() {
    swatch_ = std::clamp(setting("swatch", 0), 0, ownAt);
    rainbow_ = setting("rainbow", false);
    rainbowSpeed_ = std::clamp(setting("rainbowSpeed", 100), 25, 300);
    strength_ = std::clamp(setting("strength", 100), 20, 200);
    opacity_ = std::clamp(setting("opacity", 100), 0, 100);
    pulse_ = setting("pulse", false);
    pulseSpeed_ = std::clamp(setting("pulseSpeed", 100), 25, 250);
    ownColor(own_, "swatchCustom", {338.f, 55.f, 95.f});
    sync();
}

void GlintColor::onEnable() { sync(); }
void GlintColor::onDisable() { renderhooks::setGlintColor({false}); }

void GlintColor::preview() {
    scene::Shot s;
    s.time = scene::loop(600.f);
    s.hand = scene::Hand::sword;
    scene::Look vanilla, mine;
    vanilla.item = mine.item = {-0.42f, 0.12f, 0.f, 1.15f};
    vanilla.glint.w = 0.9f;
    mine.glint = rainbow_ ? scene::rainbow(float(rainbowSpeed_) / 100.f, color().w) : color();
    mine.glint.w *= float(strength_) / 100.f;
    if (pulse_) mine.glint.w *= 0.45f + 0.55f * (0.5f + 0.5f * std::sin(s.time * 3.f * float(pulseSpeed_) / 100.f));
    scene::pair(s, vanilla, s, mine);
}

void GlintColor::drawSettings() {
    preview();
    flag("Rainbow", rainbow_, "rainbow");
    if (rainbow_) number("Rainbow speed", rainbowSpeed_, "rainbowSpeed", 25, 300, "%d %%");
    else tint("Color", "swatch", glPalette, swatch_, own_);
    number("Brightness", strength_, "strength", 20, 200, "%d %%");
    number("Opacity", opacity_, "opacity", 0, 100, opacity_ ? "%d %%" : "Hidden");

    const theme::Aside more("More");
    flag("Pulse", pulse_, "pulse");
    if (pulse_) number("Pulse speed", pulseSpeed_, "pulseSpeed", 25, 250, "%d %%");
}

static const i18n::Entry german[] = {
    {"Your own enchantment glint.", "Eigene Farbe für den Zauberglanz."},
    {"Color", "Farbe"},
    {"Rainbow", "Regenbogen"},
    {"Rainbow speed", "Tempo des Regenbogens"},
    {"Opacity", "Deckkraft"},
    {"Pulse speed", "Tempo des Pulsierens"},
    {"Gives the shimmer on enchanted armor and tools your own color, or hides it.",
     "Gibt dem Schimmer auf verzauberter Rüstung und Werkzeugen deine eigene Farbe oder blendet ihn aus."},
    {"Brightness", "Helligkeit"},
    {"Hidden", "Ausgeblendet"},
    {"Pulse", "Pulsieren"},
};
static const i18n::Table table(german);
