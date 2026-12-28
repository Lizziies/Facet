#include "Fullbright.hpp"
#include "Scene.hpp"
#include "core/Lang.hpp"
#include "game/Options.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr const char* presetLabels[] = {"Soft (3×)", "Clear (7×)", "Bright (10×)", "Max (15×)"};
constexpr float presetGamma[] = {3.f, 7.f, 10.f, 15.f};
constexpr const char* fadeLabels[] = {"Instant", "Fast", "Smooth"};
constexpr float fadeDurationMs[] = {0.f, 180.f, 450.f};
} // namespace

Fullbright::Fullbright()
    : Module("Fullbright",
             "Makes caves and nights bright without torches or night vision. Turning it off brings your own brightness back.") {
    present("Fullbright", "Visual", "bright", "A clear view in caves and at night.");
}

bool Fullbright::available() const { return gameopts::gammaAvailable(); }

void Fullbright::sync() {
    float ms = fadeDurationMs[std::clamp(fadeMode_.load(std::memory_order_relaxed), 0, int(std::size(fadeDurationMs)) - 1)];
    gameopts::setFullbright(active(), gamma_.load(std::memory_order_relaxed), ms);
}

void Fullbright::readSettings() {
    gamma_ = std::clamp(setting("gamma", 10.f), 1.5f, 15.f);
    fadeMode_ = std::clamp(setting("fadeMode", 1), 0, int(std::size(fadeLabels)) - 1);
    sync();
}

void Fullbright::onEnable() { sync(); }
void Fullbright::onDisable() {
    float ms = fadeDurationMs[std::clamp(fadeMode_.load(std::memory_order_relaxed), 0, int(std::size(fadeDurationMs)) - 1)];
    gameopts::setFullbright(false, gamma_.load(std::memory_order_relaxed), ms);
}

void Fullbright::preview() {
    scene::Shot s;
    s.night = true;
    s.hand = scene::Hand::sword;
    scene::Look mine;
    mine.gamma = gamma_;
    scene::pair(s, mine);
}

void Fullbright::drawSettings() {
    preview();
    int preset = -1;
    for (int i = 0; i < int(std::size(presetGamma)); i++)
        if (std::fabs(gamma_ - presetGamma[i]) < 0.2f) preset = i;
    if (theme::chips("fbPreset", presetLabels, preset)) {
        gamma_ = presetGamma[preset];
        settings()["gamma"] = presetGamma[preset];
        saved();
        sync();
    }
    theme::gap();
    real("Brightness", gamma_, "gamma", 1.5f, 15.f, 0.5f, 10.f, "%.1f×");
    pick("When you switch it", "fadeMode", fadeLabels, fadeMode_);
}

static const i18n::Entry german[] = {
    {"A clear view in caves and at night.", "Klare Sicht in Höhlen und nachts."},
    {"Soft (3×)", "Sanft (3×)"},
    {"Clear (7×)", "Klar (7×)"},
    {"Bright (10×)", "Hell (10×)"},
    {"Max (15×)", "Max (15×)"},
    {"Instant", "Sofort"},
    {"Fast", "Schnell"},
    {"Smooth", "Weich"},
    {"Makes caves and nights bright without torches or night vision. Turning it off brings your own brightness back.",
     "Macht Höhlen und Nächte hell, ohne Fackeln und Nachtsicht. Schaltest du es aus, kommt deine eigene Helligkeit zurück."},
    {"Brightness", "Helligkeit"},
    {"When you switch it", "Beim Umschalten"},
};
static const i18n::Table table(german);
