#include "Saturation.hpp"
#include "Scene.hpp"
#include "core/Lang.hpp"
#include "hook/PostFx.hpp"
#include "ui/Theme.hpp"

#include <algorithm>

namespace {

Saturation* self = nullptr;

}

Saturation::Saturation()
    : Module("Saturation",
             "Makes Minecraft's colors richer or calmer, brighter, warmer or cooler. Only the world changes, your displays "
             "and the menu keep their colors. Off, it costs nothing.") {
    present("Saturation", "Visual", "sat", "Richer colors and contrast.");
    warning_ = "May lower FPS a little on older graphics cards. Costs nothing when off.";
    self = this;
}

Saturation::~Saturation() {
    self = nullptr;
    postfx::setSaturation(false, 1.f, 1.f, 0.f);
}

Grade Saturation::worn() {
    if (!self || !self->enabled()) return {};
    return {float(self->saturation_) / 100.f, float(self->vibrance_) / 100.f, float(self->contrast_) / 100.f, float(self->brightness_) / 100.f, float(self->warmth_) / 100.f};
}

void Saturation::sync() {
    postfx::setSaturation(active(), float(saturation_.load()) / 100.f, float(contrast_.load()) / 100.f,
                          float(vibrance_.load()) / 100.f, float(brightness_.load()) / 100.f, float(warmth_.load()) / 100.f);
}

void Saturation::readSettings() {
    saturation_ = std::clamp(setting("saturation", 130), 0, 220);
    vibrance_ = std::clamp(setting("vibrance", 15), -50, 100);
    contrast_ = std::clamp(setting("contrast", 104), 70, 150);
    brightness_ = std::clamp(setting("brightness", 100), 60, 160);
    warmth_ = std::clamp(setting("warmth", 0), -100, 100);
    sync();
}

void Saturation::onEnable() { sync(); }
void Saturation::onDisable() { postfx::setSaturation(false, 1.f, 1.f, 0.f); }

void Saturation::save() {
    auto& s = settings();
    s["saturation"] = saturation_.load();
    s["vibrance"] = vibrance_.load();
    s["contrast"] = contrast_.load();
    s["brightness"] = brightness_.load();
    s["warmth"] = warmth_.load();
    saved();
    sync();
}

bool Saturation::uses(int saturation, int vibrance, int contrast) const {
    return saturation_ == saturation && vibrance_ == vibrance && contrast_ == contrast;
}

void Saturation::use(int saturation, int vibrance, int contrast) {
    saturation_ = saturation;
    vibrance_ = vibrance;
    contrast_ = contrast;
    save();
}

void Saturation::preview() {
    scene::Shot s;
    s.hand = scene::Hand::sword;
    s.aside = true;
    scene::Look mine;
    mine.saturation = float(saturation_) / 100.f;
    mine.vibrance = float(vibrance_) / 100.f;
    mine.contrast = float(contrast_) / 100.f;
    mine.brightness = float(brightness_) / 100.f;
    mine.warmth = float(warmth_) / 100.f;
    scene::pair(s, mine);
}

void Saturation::drawSettings() {
    preview();
    int sat = saturation_, vib = vibrance_, con = contrast_, light = brightness_, warm = warmth_;
    bool changed = false;
    changed |= theme::slider("Saturation", &sat, 0, 220, "%d %%", true);
    changed |= theme::slider("Vibrance", &vib, -50, 100, "%+d %%", true);
    changed |= theme::slider("Contrast", &con, 70, 150, "%d %%", true);
    changed |= theme::slider("Brightness", &light, 60, 160, "%d %%", true);
    changed |= theme::slider("Color temperature", &warm, -100, 100, "%+d", true);
    theme::tooltip("To the right the picture gets warmer, to the left cooler.");
    if (!changed) return;
    saturation_ = sat;
    vibrance_ = vib;
    contrast_ = con;
    brightness_ = light;
    warmth_ = warm;
    save();
}

static const i18n::Entry german[] = {
    {"Richer colors and contrast.", "Kräftigere Farben und Kontrast."},
    {"Makes Minecraft's colors richer or calmer, brighter, warmer or cooler. Only the world changes, your displays "
     "and the menu keep their colors. Off, it costs nothing.",
     "Macht Minecrafts Farben kräftiger oder ruhiger, heller, wärmer oder kühler. Nur die Welt ändert sich, deine "
     "Anzeigen und das Menü behalten ihre Farben. Aus kostet es nichts."},
    {"Brightness", "Helligkeit"},
    {"Color temperature", "Farbtemperatur"},
    {"To the right the picture gets warmer, to the left cooler.", "Nach rechts wird das Bild wärmer, nach links kühler."},
    {"Saturation", "Sättigung"},
    {"Vibrance", "Farbdynamik"},
    {"Contrast", "Kontrast"},
};
static const i18n::Table table(german);
