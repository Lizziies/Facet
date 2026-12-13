#include "SmoothFov.hpp"
#include "FovMotion.hpp"
#include "core/Guard.hpp"
#include "core/Lang.hpp"
#include "hook/Hook.hpp"
#include "hook/Input.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"
#include <chrono>

namespace {
using Clock = std::chrono::steady_clock;
using GetFov = float (*)(uintptr_t, float, bool);
GetFov original{};
bool installed{};
std::atomic<int> smoothing{90}, strength{2};
std::atomic<bool> turning{false};
std::atomic<unsigned> generation{0};

float getFov(uintptr_t camera, float partial, bool world) {
    hook::Active active;
    float value = original(camera, partial, world);
    unsigned token = generation.load(std::memory_order_acquire);
    // The hand and UI passes request a fixed base of 70. Leave those alone.
    if (!world || !(token & 1)) return value;
    guard::call("smooth fov", [&] {
        static thread_local fov::Filter filter;
        static thread_local uintptr_t owner;
        static thread_local unsigned seen;
        static thread_local Clock::time_point last;
        if (ui::capturing() || !input::gameMouse()) {
            filter.ready = false;
            return;
        }
        auto now = Clock::now();
        if (owner != camera || token != seen) filter.ready = false;
        float dt = std::chrono::duration<float>(now - last).count();
        owner = camera;
        seen = token;
        last = now;
        value = filter.step(value, dt, fov::position.load(std::memory_order_relaxed),
                            smoothing.load(), turning.load() ? strength.load() : 0);
    });
    return value;
}
}

SmoothFov::SmoothFov()
    : Module("Smooth FOV", "Ease field of view changes when sprinting or stopping. Mouse aim stays direct.") {
    present("Smooth FOV", "Visual", "crosshair", "Softer field of view transitions.");
    smoothing = std::clamp(setting("smoothMs", 90), 0, 300);
    turning = setting("turning", false);
    strength = std::clamp(setting("degrees", 2), 0, 8);
    auto game = sigs::stats().game;
    if (game != "1.26.65" && game != "1.26.70") return;
    const char* name = "LevelRendererPlayer::getFov";
    if (auto fn = sigs::address(name))
        installed = hook::install(name, reinterpret_cast<void*>(fn), getFov, &original);
}

bool SmoothFov::available() const { return installed; }
void SmoothFov::onEnable() {
    fov::tracking = turning && strength > 0;
    generation.fetch_add(1);
}
void SmoothFov::onDisable() {
    fov::tracking = false;
    generation.fetch_add(1);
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
    fov::tracking = enabled() && turning && amount > 0;
    settings()["smoothMs"] = ms;
    settings()["degrees"] = amount;
    settings()["turning"] = turning.load();
    saved();
}

static const i18n::Entry german[] = {
    {"Softer field of view transitions.", "Weiche Übergänge beim Sichtfeldwechsel."},
    {"Ease field of view changes when sprinting or stopping. Mouse aim stays direct.",
     "Glättet Sichtfeldwechsel beim Sprinten und Anhalten. Die Maus reagiert weiterhin direkt."},
    {"FOV smoothing", "Sichtfeldglättung"},
    {"Widen FOV on mouse turns", "Sichtfeld beim Drehen erweitern"},
    {"Maximum increase", "Maximale Erweiterung"},
    {"Longer smoothing makes transitions softer. Set it to 0 ms to test turning alone.",
     "Mehr Zeit macht Übergänge weicher. Mit 0 ms testest du den Dreheffekt allein."},
};
static const i18n::Table table(german);
