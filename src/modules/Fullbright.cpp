#include "Fullbright.hpp"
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
             "Raises Minecraft's brightness so caves and night fights stay clearly lit without torches or night vision. "
             "Costs zero FPS and restores your original brightness whenever you turn it off or unload Facet.") {
    present("Fullbright", "Visual", "bright", "See clearly in caves and at night at zero FPS cost.");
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

void Fullbright::save() {
    auto& s = settings();
    s["gamma"] = gamma_.load();
    s["fadeMode"] = fadeMode_.load();
    saved();
    sync();
}

void Fullbright::drawSettings() {
    float g = gamma_;
    int p = -1;
    for (int i = 0; i < int(std::size(presetGamma)); i++)
        if (std::fabs(g - presetGamma[i]) < 0.2f) p = i;

    theme::heading("Presets");
    if (theme::chips("fbPreset", presetLabels, p) && p >= 0 && p < int(std::size(presetGamma))) {
        gamma_ = presetGamma[p];
        save();
        g = gamma_;
    }
    theme::tooltip("Quickly picks a balanced cave or full-visibility brightness level.");

    if (theme::sliderf("Brightness level", &g, 1.5f, 15.f, 0.5f, 10.f, "%.1f×")) {
        gamma_ = g;
        save();
    }
    theme::tooltip("Fine-tunes the live gamma multiplier (1.5× subtle up to 15.0× maximum).");

    theme::heading("Transition");
    int fm = fadeMode_;
    if (theme::chips("fbFade", fadeLabels, fm)) {
        fadeMode_ = fm;
        save();
    }
    theme::tooltip("Blends brightness smoothly when toggling Fullbright on or off instead of snapping.");

    theme::hint("Changes only the game's live gamma value directly — zero extra rendering overhead.");
}

static const i18n::Entry german[] = {
    {"See clearly in caves and at night at zero FPS cost.", "Klare Sicht in Höhlen und bei Nacht ohne FPS-Verlust."},
    {"Raises Minecraft's brightness so caves and night fights stay clearly lit without torches or night vision. "
     "Costs zero FPS and restores your original brightness whenever you turn it off or unload Facet.",
     "Hebt Minecrafts Helligkeit an, damit Höhlen und Nachtkämpfe ohne Fackeln oder Nachtsicht klar bleiben. "
     "Kostet null FPS und stellt deine ursprüngliche Helligkeit beim Ausschalten sauber wieder her."},
    {"Presets", "Vorlagen"},
    {"Soft (3×)", "Sanft (3×)"},
    {"Clear (7×)", "Klar (7×)"},
    {"Bright (10×)", "Hell (10×)"},
    {"Max (15×)", "Max (15×)"},
    {"Quickly picks a balanced cave or full-visibility brightness level.",
     "Wählt schnell eine passende Helligkeitsstufe für Höhlen oder volle Sicht."},
    {"Brightness level", "Helligkeitsstufe"},
    {"Fine-tunes the live gamma multiplier (1.5× subtle up to 15.0× maximum).",
     "Regelt den Live-Gamma-Wert genau (1,5× dezent bis 15,0× maximal)."},
    {"Transition", "Übergang"},
    {"Instant", "Sofort"},
    {"Fast", "Schnell"},
    {"Smooth", "Weich"},
    {"Blends brightness smoothly when toggling Fullbright on or off instead of snapping.",
     "Blendet die Helligkeit beim An- und Ausschalten weich um statt hart umzuspringen."},
    {"Changes only the game's live gamma value directly — zero extra rendering overhead.",
     "Ändert nur den Live-Gamma-Wert des Spiels direkt – null zusätzlicher Render-Aufwand."},
};
static const i18n::Table table(german);
