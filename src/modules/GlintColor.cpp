#include "GlintColor.hpp"
#include "core/Lang.hpp"
#include "game/RenderHooks.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr theme::Swatch glPalette[] = {
    {"Pink", 0xF28DB2}, {"Purple", 0xB79CFF}, {"Cyan", 0x5CE1E6}, {"Mint", 0x7FE8C3},
    {"Gold", 0xFFD27A}, {"Red", 0xFF5A6E},    {"White", 0xFFFFFF}, {"Custom", 0xF28DB2, true},
};
constexpr int customIdx = int(std::size(glPalette)) - 1;
} // namespace

GlintColor::GlintColor()
    : Module("Glint Color",
             "Recolours the enchantment glint on armor and tools with any colour, rainbow speed, pulse shimmer, "
             "opacity (0 % disables glint) and intensity — zero shader compilation overhead.") {
    present("Glint Color", "Visual", "glint", "Custom enchantment glint colour, shimmer and opacity.");
}

bool GlintColor::available() const { return renderhooks::glintAvailable(); }

void GlintColor::sync() {
    float r = 0.95f, g = 0.55f, b = 0.70f;
    int idx = std::clamp(swatch_.load(), 0, customIdx);
    if (idx == customIdx) {
        ImGui::ColorConvertHSVtoRGB(std::fmod(hue_, 360.f) / 360.f, sat_ / 100.f, val_ / 100.f, r, g, b);
    } else {
        unsigned hex = glPalette[idx].rgb;
        r = float((hex >> 16) & 0xFF) / 255.f;
        g = float((hex >> 8) & 0xFF) / 255.f;
        b = float(hex & 0xFF) / 255.f;
    }
    renderhooks::GlintCfg cfg;
    cfg.enabled = active();
    cfg.rainbow = rainbow_.load();
    cfg.r = r;
    cfg.g = g;
    cfg.b = b;
    cfg.a = float(opacity_.load()) / 100.f;
    cfg.strength = float(strength_.load()) / 100.f;
    cfg.rainbowSpeed = float(rainbowSpeed_.load()) / 100.f;
    cfg.pulse = pulse_.load();
    cfg.pulseSpeed = float(pulseSpeed_.load()) / 100.f;
    renderhooks::setGlintColor(cfg);
}

void GlintColor::readSettings() {
    swatch_ = std::clamp(setting("swatch", 0), 0, customIdx);
    rainbow_ = setting("rainbow", false);
    rainbowSpeed_ = std::clamp(setting("rainbowSpeed", 100), 25, 300);
    strength_ = std::clamp(setting("strength", 100), 20, 200);
    opacity_ = std::clamp(setting("opacity", 100), 0, 100);
    pulse_ = setting("pulse", false);
    pulseSpeed_ = std::clamp(setting("pulseSpeed", 100), 25, 250);
    hue_ = std::clamp(setting("hue", 338.f), 0.f, 360.f);
    sat_ = std::clamp(setting("sat", 55.f), 0.f, 100.f);
    val_ = std::clamp(setting("val", 95.f), 0.f, 100.f);
    sync();
}

void GlintColor::onEnable() { sync(); }
void GlintColor::onDisable() { renderhooks::setGlintColor({false}); }

void GlintColor::save() {
    auto& s = settings();
    s["swatch"] = swatch_.load();
    s["rainbow"] = rainbow_.load();
    s["rainbowSpeed"] = rainbowSpeed_.load();
    s["strength"] = strength_.load();
    s["opacity"] = opacity_.load();
    s["pulse"] = pulse_.load();
    s["pulseSpeed"] = pulseSpeed_.load();
    s["hue"] = hue_;
    s["sat"] = sat_;
    s["val"] = val_;
    saved();
    sync();
}

void GlintColor::drawSettings() {
    theme::heading("Color");
    theme::Swatch picks[std::size(glPalette)];
    for (size_t i = 0; i < std::size(glPalette); i++) picks[i] = glPalette[i];
    float cr, cg, cb;
    ImGui::ColorConvertHSVtoRGB(std::fmod(hue_, 360.f) / 360.f, sat_ / 100.f, val_ / 100.f, cr, cg, cb);
    picks[customIdx].rgb = (unsigned(cr * 255.f + 0.5f) << 16) | (unsigned(cg * 255.f + 0.5f) << 8) | unsigned(cb * 255.f + 0.5f);

    int pick = swatch_;
    if (theme::swatches("glSwatches", picks, pick, !rainbow_)) {
        swatch_ = pick;
        rainbow_ = false;
        save();
    }
    theme::tooltip("Picks a preset colour or opens the custom colour picker.");
    if (swatch_ == customIdx && !rainbow_) {
        if (theme::colorEdit("glCustom", hue_, sat_, val_)) save();
    }

    bool rb = rainbow_;
    if (theme::toggleRow("Rainbow", rb)) {
        rainbow_ = !rb;
        save();
    }
    theme::tooltip("Smoothly cycles the enchantment glint through all rainbow hues.");
    if (rainbow_) {
        int rs = rainbowSpeed_;
        if (theme::slider("Rainbow speed", &rs, 25, 300, "%d %%", true)) {
            rainbowSpeed_ = rs;
            save();
        }
        theme::tooltip("Controls how fast the rainbow colour cycle moves.");
    }

    theme::heading("Look & animation");
    int st = strength_, op = opacity_;
    bool changed = false;
    if (theme::slider("Glint intensity", &st, 20, 200, "%d %%", true)) changed = true;
    theme::tooltip("Boosts or softens the brightness of the shimmer.");
    if (theme::slider("Opacity", &op, 0, 100, "%d %%", true)) changed = true;
    theme::tooltip("Overall glint visibility — set to 0 % to hide enchantment glint completely.");
    if (changed) {
        strength_ = st;
        opacity_ = op;
        save();
    }

    bool pl = pulse_;
    if (theme::toggleRow("Pulse shimmer", pl)) {
        pulse_ = !pl;
        save();
    }
    theme::tooltip("Gently pulses glint intensity up and down without extra GPU passes.");
    if (pulse_) {
        int ps = pulseSpeed_;
        if (theme::slider("Pulse speed", &ps, 25, 250, "%d %%", true)) {
            pulseSpeed_ = ps;
            save();
        }
        theme::tooltip("Controls how quickly the shimmer pulses.");
    }

}

static const i18n::Entry german[] = {
    {"Custom enchantment glint colour, shimmer and opacity.", "Eigene Verzauberungsfarbe, Schimmer und Deckkraft."},
    {"Recolours the enchantment glint on armor and tools with any colour, rainbow speed, pulse shimmer, "
     "opacity (0 % disables glint) and intensity — zero shader compilation overhead.",
     "Färbt den Verzauberungsglanz auf Rüstung und Werkzeugen frei um – mit eigener Farbe, Regenbogen-Tempo, "
     "Pulsieren, Deckkraft (0 % blendet den Glanz aus) und Stärke, ganz ohne Shader-Aufwand."},
    {"Color", "Farbe"},
    {"Picks a preset colour or opens the custom colour picker.", "Wählt eine Vorlage oder öffnet die freie Farbwahl."},
    {"Rainbow", "Regenbogen"},
    {"Smoothly cycles the enchantment glint through all rainbow hues.", "Wechselt den Glanz weich durch alle Regenbogenfarben."},
    {"Rainbow speed", "Regenbogen-Tempo"},
    {"Controls how fast the rainbow colour cycle moves.", "Bestimmt, wie schnell der Regenbogen durchläuft."},
    {"Look & animation", "Aussehen & Animation"},
    {"Glint intensity", "Glanz-Stärke"},
    {"Boosts or softens the brightness of the shimmer.", "Verstärkt oder dämpft die Leuchtkraft des Glanzes."},
    {"Opacity", "Deckkraft"},
    {"Overall glint visibility — set to 0 % to hide enchantment glint completely.",
     "Sichtbarkeit des Glanzes – bei 0 % wird der Verzauberungsglanz komplett ausgeblendet."},
    {"Pulse shimmer", "Pulsierender Schimmer"},
    {"Gently pulses glint intensity up and down without extra GPU passes.",
     "Lässt die Stärke des Glanzes sanft auf- und abschwellen, ohne Extra-GPU-Last."},
    {"Pulse speed", "Puls-Tempo"},
    {"Controls how quickly the shimmer pulses.", "Bestimmt, wie schnell der Glanz pulsiert."},
};
static const i18n::Table table(german);
