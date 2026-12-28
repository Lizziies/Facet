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
    : Module("Smooth FOV", "Eases the wider view when you sprint, stop or get a speed effect. Your aim stays direct.") {
    present("Smooth FOV", "Visual", "crosshair", "Softer changes when you sprint.");
}

void SmoothFov::readSettings() {
    smoothing = std::clamp(setting("smoothMs", 90), 0, 300);
    turning = setting("turning", false);
    strength = std::clamp(setting("degrees", 2), 0, 8);
    mainChanged();
}

void SmoothFov::mainChanged() {
    camera::setSmoothFov({enabled() && !yields(), smoothing.load(), turning.load(), strength.load()});
}

bool SmoothFov::available() const { return camera::fovHooked(); }

bool SmoothFov::yields() const { return !client::facetFeel(); }

std::string SmoothFov::yieldNote() const {
    return i18n::fmt("{} leads the camera, so Smooth FOV rests. Set Camera & input to Facet in the launcher to use it.",
                     mainclient::name(client::mainChoice().main));
}

void SmoothFov::onEnable() {
    camera::resetSmoothFov();
    mainChanged();
}

void SmoothFov::onDisable() {
    camera::resetSmoothFov();
    camera::setSmoothFov({false, smoothing.load(), turning.load(), strength.load()});
}

void SmoothFov::drawSettings() {
    number("How soft", smoothing, "smoothMs", 0, 300, smoothing ? "%d ms" : "Off", "How long the view takes to widen when you sprint and to narrow when you stop.");
    flag("Widen the view while turning fast", turning, "turning");
    if (turning) number("At most", strength, "degrees", 0, 8, "%d°");
}

static const i18n::Entry german[] = {
    {"Softer changes when you sprint.", "Weichere Übergänge beim Sprinten."},
    {"{} leads the camera, so Smooth FOV rests. Set Camera & input to Facet in the launcher to use it.",
     "{} führt die Kamera, deshalb ruht Smooth FOV. Stell im Launcher Kamera & Eingabe auf Facet, um es zu nutzen."},
    {"Eases the wider view when you sprint, stop or get a speed effect. Your aim stays direct.",
     "Macht den Wechsel des Sichtfelds weich, wenn du sprintest, anhältst oder ein Tempo-Effekt kommt. Dein Zielen bleibt "
     "direkt."},
    {"How soft", "Wie weich"},
    {"How long the view takes to widen when you sprint and to narrow when you stop.",
     "Wie lange das Sichtfeld beim Sprinten zum Weiten und beim Anhalten zum Verengen braucht."},
    {"Widen the view while turning fast", "Sichtfeld beim schnellen Drehen weiten"},
    {"At most", "Höchstens"},
};
static const i18n::Table table(german);
