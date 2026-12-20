#include "Zoom.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "game/Camera.hpp"
#include "hook/Input.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <atomic>

namespace {

std::atomic<Zoom*> instance{nullptr};
std::atomic<int> pickedZoomKey{-1};
bool listeningZoomKey = false;
constexpr const char* modes[] = {"Hold key", "Toggle key"};

void onPickedZoomKey(int vk) { pickedZoomKey.store(vk, std::memory_order_release); }

}

Zoom::Zoom()
    : Module("Zoom",
             "Smoothly narrows your field of view while holding or toggling a key (C by default when running solo). "
             "Optionally adjust zoom depth with the scroll wheel and soften mouse sensitivity while zoomed.") {
    present("Zoom", "Visual", "zoom", "Smooth camera zoom with scroll wheel and sensitivity control.");
    instance.store(this, std::memory_order_release);
}

Zoom::~Zoom() {
    input::setActionKey(0, 0, true, false, nullptr);
    input::setZoomWheel(false, nullptr);
    input::setMouseScale(0, 1.f);
    camera::setZoom({false, 30.f, true, 75});
    if (listeningZoomKey) {
        input::stopCapture(onPickedZoomKey);
        listeningZoomKey = false;
    }
    instance.store(nullptr, std::memory_order_release);
}

bool Zoom::available() const { return camera::fovHooked(); }
bool Zoom::yields() const { return !client::facetFeel(); }

std::string Zoom::yieldNote() const {
    return i18n::fmt("{} handles Zoom, so Facet's Zoom rests to avoid key conflicts.",
                     mainclient::name(client::mainChoice().main));
}

void Zoom::syncState(bool active) {
    zoomed_.store(active, std::memory_order_release);
    if (active) liveFov_.store(float(targetFov_.load(std::memory_order_relaxed)), std::memory_order_relaxed);
    float fov = liveFov_.load(std::memory_order_relaxed);
    camera::setZoom({active, fov, smooth_.load(std::memory_order_relaxed), smoothMs_.load(std::memory_order_relaxed)});
    input::setZoomWheel(active, [](float notches) {
        if (auto* z = instance.load(std::memory_order_acquire)) z->onWheel(notches);
    });
    if (active && scaleSens_.load(std::memory_order_relaxed)) {
        float ratio = std::clamp(fov / 70.f, 0.12f, 0.9f);
        input::setMouseScale(0, ratio);
    } else {
        input::setMouseScale(0, 1.f);
    }
}

void Zoom::onWheel(float notches) {
    if (!zoomed_.load(std::memory_order_relaxed) || !scrollZoom_.load(std::memory_order_relaxed)) return;
    float cur = liveFov_.load(std::memory_order_relaxed);
    float next = std::clamp(cur - notches * 4.f, 6.f, 65.f);
    liveFov_.store(next, std::memory_order_relaxed);
    camera::setZoom({true, next, smooth_.load(std::memory_order_relaxed), smoothMs_.load(std::memory_order_relaxed)});
    if (scaleSens_.load(std::memory_order_relaxed)) input::setMouseScale(0, std::clamp(next / 70.f, 0.12f, 0.9f));
}

void Zoom::syncKey() {
    const bool on = active();
    input::setActionKey(0, key_.load(std::memory_order_relaxed), holdMode_.load(std::memory_order_relaxed), on, [](bool st) {
        if (auto* z = instance.load(std::memory_order_acquire)) z->syncState(st);
    });
    if (!on) syncState(false);
}

void Zoom::readSettings() {
    key_ = std::clamp(setting("key", int('C')), 0, 254);
    holdMode_ = setting("holdMode", true);
    targetFov_ = std::clamp(setting("fov", 26), 8, 60);
    smooth_ = setting("smooth", true);
    smoothMs_ = std::clamp(setting("smoothMs", 75), 10, 250);
    scrollZoom_ = setting("scrollZoom", true);
    scaleSens_ = setting("scaleSens", true);
    liveFov_ = float(targetFov_.load());
    syncKey();
}

void Zoom::onEnable() { syncKey(); }

void Zoom::onDisable() {
    input::setActionKey(0, 0, true, false, nullptr);
    syncState(false);
}

void Zoom::save() {
    auto& s = settings();
    s["key"] = key_.load();
    s["holdMode"] = holdMode_.load();
    s["fov"] = targetFov_.load();
    s["smooth"] = smooth_.load();
    s["smoothMs"] = smoothMs_.load();
    s["scrollZoom"] = scrollZoom_.load();
    s["scaleSens"] = scaleSens_.load();
    saved();
    syncKey();
}

void Zoom::drawSettings() {
    if (listeningZoomKey) {
        int vk = pickedZoomKey.exchange(-1, std::memory_order_acq_rel);
        if (vk >= 0) {
            listeningZoomKey = false;
            if (vk > 0) {
                key_ = vk;
                save();
            }
        } else if (!input::capturingKey()) {
            listeningZoomKey = false;
        }
    }

    std::string shown = listeningZoomKey ? i18n::tr("Press a key …") : key_.load() ? theme::keyName(key_.load()) : i18n::tr("None");
    if (theme::buttonRow("Zoom key", shown.c_str()) && !listeningZoomKey) {
        pickedZoomKey.store(-1, std::memory_order_relaxed);
        listeningZoomKey = true;
        input::captureKey(onPickedZoomKey);
    }

    int mode = holdMode_.load() ? 0 : 1;
    if (theme::chips("zoomMode", modes, mode)) {
        holdMode_ = mode == 0;
        save();
    }

    int fov = targetFov_;
    if (theme::slider("Zoom FOV", &fov, 8, 60, "%d°")) {
        targetFov_ = fov;
        liveFov_ = float(fov);
        save();
    }

    bool sm = smooth_;
    if (theme::toggleRow("Smooth zoom transition", sm)) {
        smooth_ = !sm;
        save();
    }
    if (smooth_) {
        int ms = smoothMs_;
        if (theme::slider("Transition speed", &ms, 10, 250, "%d ms")) {
            smoothMs_ = ms;
            save();
        }
    }

    bool sc = scrollZoom_;
    if (theme::toggleRow("Adjust zoom with scroll wheel", sc)) {
        scrollZoom_ = !sc;
        save();
    }
    bool ss = scaleSens_;
    if (theme::toggleRow("Lower mouse sensitivity while zoomed", ss)) {
        scaleSens_ = !ss;
        save();
    }
    theme::hint("Scroll wheel input is absorbed while zooming so your hotbar slot stays put.");
}

static const i18n::Entry german[] = {
    {"Smooth camera zoom with scroll wheel and sensitivity control.", "Weicher Kamera-Zoom mit Mausrad und Empfindlichkeit."},
    {"Smoothly narrows your field of view while holding or toggling a key (C by default when running solo). "
     "Optionally adjust zoom depth with the scroll wheel and soften mouse sensitivity while zoomed.",
     "Verkleinert dein Sichtfeld weich beim Halten oder Umschalten einer Taste (Standard: C im Alleinbetrieb). "
     "Optional lässt sich die Stufe per Mausrad verstellen und die Maus beim Zoomen verlangsamen."},
    {"{} handles Zoom, so Facet's Zoom rests to avoid key conflicts.",
     "{} übernimmt Zoom, deshalb ruht Facets Zoom, um Tastenkonflikte zu vermeiden."},
    {"Zoom key", "Zoom-Taste"},
    {"Hold key", "Halten"},
    {"Toggle key", "Umschalten"},
    {"Zoom FOV", "Zoom-Sichtfeld"},
    {"Smooth zoom transition", "Weicher Zoom-Übergang"},
    {"Transition speed", "Übergangszeit"},
    {"Adjust zoom with scroll wheel", "Zoom per Mausrad anpassen"},
    {"Lower mouse sensitivity while zoomed", "Maus beim Zoomen verlangsamen"},
    {"Scroll wheel input is absorbed while zooming so your hotbar slot stays put.",
     "Das Mausrad wird beim Zoomen abgefangen, damit dein Hotbar-Slot bleibt, wo er ist."},
};
static const i18n::Table table(german);
