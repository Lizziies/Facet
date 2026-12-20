#include "SmoothFov.hpp"
#include "FovMotion.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "game/Camera.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <atomic>

namespace {
std::atomic<int> smoothing{90}, strength{2};
std::atomic<bool> turning{false};
}

SmoothFov::SmoothFov()
    : Module("Smooth FOV", "Ease field of view changes when sprinting or stopping. Mouse aim stays direct.") {
    present("Smooth FOV", "Visual", "crosshair", "Softer field of view transitions.");
}

void SmoothFov::readSettings() {
    smoothing = std::clamp(setting("smoothMs", 90), 0, 300);
    turning = setting("turning", false);
    strength = std::clamp(setting("degrees", 2), 0, 8);
    camera::setSmoothFov({enabled() && !yields(), smoothing.load(), turning.load(), strength.load()});
}

bool SmoothFov::available() const { return camera::fovHooked(); }

bool SmoothFov::yields() const { return !client::facetFeel(); }

std::string SmoothFov::yieldNote() const {
    return i18n::fmt("{} leads the camera, so Smooth FOV rests. Set Camera & input to Facet in the loader to use it.",
                     mainclient::name(client::mainChoice().main));
}

void SmoothFov::onEnable() {
    camera::resetSmoothFov();
    camera::setSmoothFov({!yields(), smoothing.load(), turning.load(), strength.load()});
}

void SmoothFov::onDisable() {
    camera::resetSmoothFov();
    camera::setSmoothFov({false, smoothing.load(), turning.load(), strength.load()});
}

void SmoothFov::drawSettings() {
    int ms = smoothing, amount = strength;
    bool changed = theme::slider("FOV smoothing", &ms, 0, 300, "%d ms");
    if (theme::toggleRow("Widen FOV on mouse turns", turning)) {
        turning = !turning;
        changed = true;
    }
    if (turning) changed |= theme::slider("Maximum increase", &amount, 0, 8, "%d°");
    theme::hint("Longer smoothing makes transitions softer. Set it to 0 ms to test turning alone.");
    if (!changed) return;
    smoothing = ms;
    strength = amount;
    camera::setSmoothFov({enabled() && !yields(), ms, turning.load(), amount});
    settings()["smoothMs"] = ms;
    settings()["degrees"] = amount;
    settings()["turning"] = turning.load();
    saved();
}

static const i18n::Entry german[] = {
    {"Softer field of view transitions.", "Weiche Übergänge beim Sichtfeldwechsel."},
    {"{} leads the camera, so Smooth FOV rests. Set Camera & input to Facet in the loader to use it.",
     "{} führt die Kamera, deshalb ruht Smooth FOV. Stell im Loader Kamera & Eingabe auf Facet, um es zu nutzen."},
    {"Ease field of view changes when sprinting or stopping. Mouse aim stays direct.",
     "Glättet Sichtfeldwechsel beim Sprinten und Anhalten. Die Maus reagiert weiterhin direkt."},
    {"FOV smoothing", "Sichtfeldglättung"},
    {"Widen FOV on mouse turns", "Sichtfeld beim Drehen erweitern"},
    {"Maximum increase", "Maximale Erweiterung"},
    {"Longer smoothing makes transitions softer. Set it to 0 ms to test turning alone.",
     "Mehr Zeit macht Übergänge weicher. Mit 0 ms testest du den Dreheffekt allein."},
};
static const i18n::Table table(german);
