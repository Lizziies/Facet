#include "Saturation.hpp"
#include "core/Lang.hpp"
#include "hook/PostFx.hpp"
#include "ui/Theme.hpp"

#include <algorithm>

Saturation::Saturation()
    : Module("Saturation",
             "Makes Minecraft's world colours richer with live saturation, smart vibrance and contrast sliders in a "
             "single DX11 pass before the HUD draws. Zero input latency and zero cost when disabled.") {
    present("Saturation", "Visual", "sat", "Richer colours with saturation, vibrance and contrast.");
    warning_ = "Uses a lightweight GPU post-processing pass while enabled and may slightly reduce FPS on older GPUs. Costs nothing when off.";
}

Saturation::~Saturation() { postfx::setSaturation(false, 1.f, 1.f, 0.f); }

void Saturation::sync() {
    postfx::setSaturation(active(), float(saturation_.load()) / 100.f, float(contrast_.load()) / 100.f,
                          float(vibrance_.load()) / 100.f);
}

void Saturation::readSettings() {
    saturation_ = std::clamp(setting("saturation", 130), 0, 220);
    vibrance_ = std::clamp(setting("vibrance", 15), -50, 100);
    contrast_ = std::clamp(setting("contrast", 104), 70, 150);
    sync();
}

void Saturation::onEnable() { sync(); }
void Saturation::onDisable() { postfx::setSaturation(false, 1.f, 1.f, 0.f); }

void Saturation::save() {
    auto& s = settings();
    s["saturation"] = saturation_.load();
    s["vibrance"] = vibrance_.load();
    s["contrast"] = contrast_.load();
    saved();
    sync();
}

void Saturation::drawSettings() {
    int sat = saturation_, vib = vibrance_, con = contrast_;
    bool changed = false;
    changed |= theme::slider("Saturation", &sat, 0, 220, "%d %%", true);
    changed |= theme::slider("Vibrance", &vib, -50, 100, "%+d %%", true);
    changed |= theme::slider("Contrast", &con, 70, 150, "%d %%", true);
    if (!changed) return;
    saturation_ = sat;
    vibrance_ = vib;
    contrast_ = con;
    save();
}

static const i18n::Entry german[] = {
    {"Richer colours with saturation, vibrance and contrast.", "Kräftigere Farben durch Sättigung, Dynamik und Kontrast."},
    {"Makes Minecraft's world colours richer with live saturation, smart vibrance and contrast sliders in a "
     "single DX11 pass before the HUD draws. Zero input latency and zero cost when disabled.",
     "Macht Minecrafts Farben kräftiger mit Live-Reglern für Sättigung, Dynamik und Kontrast in einem einzelnen "
     "DX11-Pass vor dem HUD. Null Input-Lag, null Kosten wenn aus."},
    {"Saturation", "Sättigung"},
    {"Vibrance", "Farbdynamik"},
    {"Contrast", "Kontrast"},
};
static const i18n::Table table(german);
