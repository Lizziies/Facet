#include "FireHeight.hpp"
#include "core/Lang.hpp"
#include "game/RenderHooks.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <iterator>

namespace {
constexpr theme::Swatch firePalette[] = {
    {"Pink", 0xF28DB2}, {"Cyan", 0x5CE1E6}, {"Purple", 0xB79CFF},
    {"Mint", 0x7FE8C3}, {"Gold", 0xFFD27A}, {"Red", 0xFF5A6E}, {"White", 0xFFFFFF},
};
}

FireHeight::FireHeight()
    : Module("Fire Height",
             "Lowers, shrinks, tints or completely hides the first-person burning overlay while you are on fire, "
             "without affecting pumpkins, spyglasses or portals.") {
    present("Fire Height", "Visual", "fire", "Lower, tint or hide the first-person fire overlay.");
}

bool FireHeight::available() const { return renderhooks::fireAvailable(); }

void FireHeight::sync() {
    int pick = std::clamp(swatch_.load(), 0, int(std::size(firePalette)));
    unsigned hex = pick < int(std::size(firePalette)) ? firePalette[pick].rgb : own_.rgb();
    renderhooks::FireCfg cfg;
    cfg.enabled = active();
    cfg.hide = hide_.load();
    cfg.offsetY = offsetY_.load();
    cfg.scale = scale_.load();
    cfg.opacity = float(opacity_.load()) / 100.f;
    cfg.customColor = customColor_.load();
    cfg.r = float((hex >> 16) & 0xFF) / 255.f;
    cfg.g = float((hex >> 8) & 0xFF) / 255.f;
    cfg.b = float(hex & 0xFF) / 255.f;
    renderhooks::setFireHeight(cfg);
}

void FireHeight::readSettings() {
    hide_ = setting("hide", false);
    offsetY_ = std::clamp(setting("offsetY", -0.35f), -0.7f, 0.2f);
    scale_ = std::clamp(setting("scale", 0.75f), 0.2f, 1.2f);
    opacity_ = std::clamp(setting("opacity", 90), 15, 100);
    customColor_ = setting("customColor", false);
    swatch_ = std::clamp(setting("swatch", 0), 0, int(std::size(firePalette)));
    own_.load(settings(), "own");
    sync();
}

void FireHeight::onEnable() { sync(); }
void FireHeight::onDisable() { renderhooks::setFireHeight({false}); }

void FireHeight::save() {
    auto& s = settings();
    s["hide"] = hide_.load();
    s["offsetY"] = offsetY_.load();
    s["scale"] = scale_.load();
    s["opacity"] = opacity_.load();
    s["customColor"] = customColor_.load();
    s["swatch"] = swatch_.load();
    own_.store(s, "own");
    saved();
    sync();
}

void FireHeight::drawSettings() {
    if (active()) theme::hint(renderhooks::fireDrawRecent() ? "First-person flames detected." :
                              "No flames on screen. Only affects your view while burning, not fire blocks.");
    bool h = hide_;
    if (theme::toggleRow("Hide fire overlay completely", h)) {
        hide_ = !h;
        save();
    }
    theme::tooltip("Removes the first-person flames completely while burning; third-person flames stay untouched.");
    if (!hide_) {
        float y = offsetY_, sc = scale_;
        int op = opacity_;
        bool changed = false;
        if (theme::sliderf("Vertical offset", &y, -0.70f, 0.20f, 0.05f, -0.35f, "%+.2f")) changed = true;
        theme::tooltip("Moves the flames down (negative) or up (positive) on your screen.");
        if (theme::sliderf("Flame height", &sc, 0.20f, 1.20f, 0.05f, 0.75f, "%.2f×")) changed = true;
        theme::tooltip("Scales how tall the first-person flames reach into your view.");
        if (theme::slider("Opacity", &op, 15, 100, "%d %%", true)) changed = true;
        theme::tooltip("Controls how see-through the fire overlay is (90 % is vanilla).");
        if (changed) {
            offsetY_ = y;
            scale_ = sc;
            opacity_ = op;
            save();
        }

        bool cc = customColor_;
        if (theme::toggleRow("Custom flame tint", cc)) {
            customColor_ = !cc;
            save();
        }
        theme::tooltip("Tints the burning overlay with a custom colour (e.g. soul-blue or pink).");
        if (customColor_) {
            int pick = swatch_;
            if (theme::ownSwatches("fireCol", firePalette, pick, own_, true)) {
                swatch_ = pick;
                save();
            }
        }
    }
    theme::hint("Applies strictly to the first-person fire pass; pumpkin, spyglass and portal overlays are never modified.");
}

static const i18n::Entry german[] = {
    {"First-person flames detected.", "Feuer in der Ego-Ansicht erkannt."},
    {"No flames on screen. Only affects your view while burning, not fire blocks.",
     "Kein Feuer vor der Kamera erkannt. Wirkt nur, wenn du selbst brennst. Feuerblöcke bleiben sichtbar."},
    {"Lower, tint or hide the first-person fire overlay.", "Senkt, färbt oder blendet das First-Person-Feuer aus."},
    {"Lowers, shrinks, tints or completely hides the first-person burning overlay while you are on fire, "
     "without affecting pumpkins, spyglasses or portals.",
     "Senkt, verkleinert, färbt oder blendet das First-Person-Feuer beim Brennen aus – ohne Kürbis, Fernrohr oder Portal zu berühren."},
    {"Hide fire overlay completely", "Feuer-Overlay komplett ausblenden"},
    {"Removes the first-person flames completely while burning; third-person flames stay untouched.",
     "Entfernt die Flammen in der Ego-Ansicht komplett; die Third-Person-Flammen bleiben gleich."},
    {"Vertical offset", "Vertikaler Versatz"},
    {"Moves the flames down (negative) or up (positive) on your screen.",
     "Schiebt die Flammen nach unten (negativ) oder oben (positiv)."},
    {"Flame height", "Flammenhöhe"},
    {"Scales how tall the first-person flames reach into your view.",
     "Bestimmt, wie hoch die Flammen ins Sichtfeld ragen."},
    {"Opacity", "Deckkraft"},
    {"Controls how see-through the fire overlay is (90 % is vanilla).",
     "Steuert, wie durchsichtig das Feuer-Overlay ist (90 % ist Standard)."},
    {"Custom flame tint", "Eigene Flammenfarbe"},
    {"Tints the burning overlay with a custom colour (e.g. soul-blue or pink).",
     "Färbt das Feuer-Overlay ein, zum Beispiel blau oder rosa."},
    {"Applies strictly to the first-person fire pass; pumpkin, spyglass and portal overlays are never modified.",
     "Greift nur beim echten First-Person-Feuer; Kürbis, Fernrohr und Portal bleiben unberührt."},
};
static const i18n::Table table(german);
