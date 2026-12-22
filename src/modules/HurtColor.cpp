#include "HurtColor.hpp"
#include "core/Lang.hpp"
#include "game/RenderHooks.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr theme::Swatch hcPalette[] = {
    {"Princess Pink", 0xF850F8}, {"Facet Pink", 0xF28DB2}, {"Purple", 0xB79CFF}, {"Cyan", 0x5CE1E6},
    {"Mint", 0x7FE8C3},          {"Gold", 0xFFD27A},       {"Red", 0xFF3344},    {"White", 0xFFFFFF},
    {"Custom", 0xF850F8, true},
};
constexpr int customIdx = int(std::size(hcPalette)) - 1;
constexpr const char* targetLabels[] = {"All", "Enemies only", "Only me"};
}

HurtColor::HurtColor()
    : Module("Hurt Color",
             "Changes the flash colour when players and mobs take damage and replaces hit-color resource packs "
             "(defaults to Princess Pink) with full live colour, opacity, target filter and rainbow controls.") {
    present("Hurt Color", "Combat", "hurt", "Custom hit flash colour on players and mobs.");
}

bool HurtColor::available() const { return renderhooks::hurtColorAvailable(); }

void HurtColor::sync() {
    float r = 0.973f, g = 0.314f, b = 0.973f;
    int idx = std::clamp(swatch_.load(), 0, customIdx);
    if (idx == customIdx) {
        ImGui::ColorConvertHSVtoRGB(std::fmod(hue_, 360.f) / 360.f, sat_ / 100.f, val_ / 100.f, r, g, b);
    } else {
        unsigned hex = hcPalette[idx].rgb;
        r = float((hex >> 16) & 0xFF) / 255.f;
        g = float((hex >> 8) & 0xFF) / 255.f;
        b = float(hex & 0xFF) / 255.f;
    }
    renderhooks::setHurtColor({active(), rainbow_.load(), r, g, b, float(opacity_.load()) / 100.f, target_.load()});
}

void HurtColor::readSettings() {
    swatch_ = std::clamp(setting("swatch", 0), 0, customIdx);
    rainbow_ = setting("rainbow", false);
    opacity_ = std::clamp(setting("opacity", 80), 15, 100);
    target_ = std::clamp(setting("target", 0), 0, 2);
    hue_ = std::clamp(setting("hue", 300.f), 0.f, 360.f);
    sat_ = std::clamp(setting("sat", 68.f), 0.f, 100.f);
    val_ = std::clamp(setting("val", 97.f), 0.f, 100.f);
    sync();
}

void HurtColor::onEnable() { sync(); }
void HurtColor::onDisable() { sync(); }

void HurtColor::save() {
    auto& s = settings();
    s["swatch"] = swatch_.load();
    s["rainbow"] = rainbow_.load();
    s["opacity"] = opacity_.load();
    s["target"] = target_.load();
    s["hue"] = hue_;
    s["sat"] = sat_;
    s["val"] = val_;
    saved();
    sync();
}

void HurtColor::drawSettings() {
    theme::heading("Applies to");
    int tgt = target_;
    if (theme::chips("hcTarget", targetLabels, tgt)) {
        target_ = tgt;
        save();
    }

    theme::heading("Color");
    theme::Swatch picks[std::size(hcPalette)];
    for (size_t i = 0; i < std::size(hcPalette); i++) picks[i] = hcPalette[i];
    float cr, cg, cb;
    ImGui::ColorConvertHSVtoRGB(std::fmod(hue_, 360.f) / 360.f, sat_ / 100.f, val_ / 100.f, cr, cg, cb);
    picks[customIdx].rgb = (unsigned(cr * 255.f + 0.5f) << 16) | (unsigned(cg * 255.f + 0.5f) << 8) | unsigned(cb * 255.f + 0.5f);

    int pick = swatch_;
    if (theme::swatches("hcSwatches", picks, pick, !rainbow_)) {
        swatch_ = pick;
        rainbow_ = false;
        save();
    }
    if (swatch_ == customIdx && !rainbow_) {
        if (theme::colorEdit("hcCustom", hue_, sat_, val_)) save();
    }
    bool rb = rainbow_;
    if (theme::toggleRow("Rainbow", rb)) {
        rainbow_ = !rb;
        save();
    }
    int op = opacity_;
    if (theme::slider("Intensity", &op, 15, 100, "%d %%")) {
        opacity_ = op;
        save();
    }
    theme::hint("Matches your HitColor resource pack out of the box (Princess Pink, 80 %). Restores vanilla red automatically when turned off.");
}

static const i18n::Entry german[] = {
    {"Custom hit flash colour on players and mobs.", "Eigene Trefferfarbe bei Spielern und Mobs."},
    {"Changes the flash colour when players and mobs take damage and replaces hit-color resource packs "
     "(defaults to Princess Pink) with full live colour, opacity, target filter and rainbow controls.",
     "Ändert die Trefferfarbe bei Spielern und Mobs und ersetzt dein HitColor-Texture-Pack direkt im Client "
     "(Standard: Princess Pink) mit Live-Farbwahl, Stärke, Ziel-Filter und Regenbogen."},
    {"Applies to", "Gilt für"},
    {"All", "Alle"},
    {"Enemies only", "Nur Gegner"},
    {"Only me", "Nur ich"},
    {"Princess Pink", "Princess Pink"},
    {"Facet Pink", "Facet-Rosa"},
    {"Intensity", "Stärke"},
    {"Matches your HitColor resource pack out of the box (Princess Pink, 80 %). Restores vanilla red automatically when turned off.",
     "Entspricht direkt deinem HitColor-Pack (Princess Pink, 80 %). Stellt beim Ausschalten automatisch Vanilla-Rot wieder her."},
};
static const i18n::Table table(german);
