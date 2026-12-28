#include "Zoom.hpp"
#include "Scene.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "game/Camera.hpp"
#include "hook/Input.hpp"
#include "ui/Bind.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <atomic>

namespace {

std::atomic<Zoom*> instance{nullptr};
constexpr const char* modes[] = {"Hold key", "Press to toggle"};

}

Zoom::Zoom()
    : Module("Zoom",
             "Brings things closer while you hold a key, or after one press. The mouse wheel changes how close.") {
    present("Zoom", "Visual", "zoom", "Smooth, and on the mouse wheel.");
    instance.store(this, std::memory_order_release);
}

Zoom::~Zoom() {
    input::setActionKey(0, 0, true, false, nullptr);
    input::setZoomWheel(false, nullptr);
    input::setMouseScale(0, 1.f);
    camera::setZoom({false, 30.f, true, 75});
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
    const float kept = kept_.load(std::memory_order_relaxed);
    if (active) liveFov_.store(keepWheel_ && scrollZoom_ && kept > 0.f ? kept : float(targetFov_.load(std::memory_order_relaxed)), std::memory_order_relaxed);
    float fov = liveFov_.load(std::memory_order_relaxed);
    camera::setZoom({active, fov, smooth_.load(std::memory_order_relaxed), smoothMs_.load(std::memory_order_relaxed)});
    input::setZoomWheel(active, [](float notches) {
        if (auto* z = instance.load(std::memory_order_acquire)) z->onWheel(notches);
    });
    input::setMouseScale(0, active ? mouseScale(fov) : 1.f);
}

float Zoom::mouseScale(float fov) const {
    if (!scaleSens_.load(std::memory_order_relaxed)) return 1.f;
    return std::clamp(fov / 70.f, 0.12f, 0.9f) * float(mouse_.load(std::memory_order_relaxed)) / 100.f;
}

void Zoom::onWheel(float notches) {
    if (!zoomed_.load(std::memory_order_relaxed) || !scrollZoom_.load(std::memory_order_relaxed)) return;
    float cur = liveFov_.load(std::memory_order_relaxed);
    float next = std::clamp(cur - notches * float(step_.load(std::memory_order_relaxed)), 6.f, 65.f);
    kept_.store(next, std::memory_order_relaxed);
    liveFov_.store(next, std::memory_order_relaxed);
    camera::setZoom({true, next, smooth_.load(std::memory_order_relaxed), smoothMs_.load(std::memory_order_relaxed)});
    input::setMouseScale(0, mouseScale(next));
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
    keepWheel_ = setting("keepWheel", false);
    mouse_ = std::clamp(setting("mouse", 100), 30, 200);
    step_ = std::clamp(setting("step", 4), 1, 10);
    kept_ = 0.f;
    liveFov_ = float(targetFov_.load());
    syncKey();
}

void Zoom::onEnable() { syncKey(); }

void Zoom::onDisable() {
    input::setActionKey(0, 0, true, false, nullptr);
    syncState(false);
}

void Zoom::save() {
    settings()["key"] = key_.load();
    saved();
    syncKey();
}

void Zoom::preview() {
    const float t = scene::loop(3.4f), ease = smooth_ ? float(smoothMs_) * 0.003f : 0.f;
    scene::Shot s;
    s.time = t;
    s.hand = scene::Hand::sword;
    scene::Look vanilla, mine;
    vanilla.fov = 70.f;
    mine.fov = 70.f + (float(targetFov_) - 70.f) * (scene::rise(t, 0.8f, 0.8f + ease) - scene::rise(t, 2.4f, 2.4f + ease));
    scene::pair(s, vanilla, s, mine);
}

void Zoom::drawSettings() {
    preview();
    if (int vk = bind::holdRow(this, "Zoom key"); vk > 0) {
        key_ = vk;
        save();
    }

    int mode = holdMode_.load() ? 0 : 1;
    if (theme::chips("zoomMode", modes, mode)) {
        holdMode_ = mode == 0;
        settings()["holdMode"] = mode == 0;
        save();
    }
    theme::gap();
    if (number("How close", targetFov_, "fov", 8, 60, "%d°", "The field of view while zoomed: less is closer.")) kept_ = 0.f;
    flag("Change it with the mouse wheel", scrollZoom_, "scrollZoom", "Your hotbar slot stays put while you zoom.");
    flag("Smooth zoom", smooth_, "smooth");
    flag("Slow the mouse down while zoomed", scaleSens_, "scaleSens");
    if (scaleSens_) number("Mouse speed", mouse_, "mouse", 30, 200, "%d %%", "100 % turns the picture as fast as without the zoom.");

    if (!smooth_ && !scrollZoom_) return;
    const theme::Aside more("More");
    if (smooth_) number("Transition time", smoothMs_, "smoothMs", 10, 250, "%d ms");
    if (!scrollZoom_) return;
    number("Wheel step", step_, "step", 1, 10, "%d°");
    flag("Remember what the wheel set", keepWheel_, "keepWheel", "The next zoom starts where the last one ended.");
}

static const i18n::Entry german[] = {
    {"Smooth, and on the mouse wheel.", "Weich und mit dem Mausrad."},
    {"{} handles Zoom, so Facet's Zoom rests to avoid key conflicts.",
     "{} übernimmt Zoom, deshalb ruht Facets Zoom, um Tastenkonflikte zu vermeiden."},
    {"Zoom key", "Zoom-Taste"},
    {"Hold key", "Halten"},
    {"Press to toggle", "Umschalten"},
    {"Brings things closer while you hold a key, or after one press. The mouse wheel changes how close.",
     "Holt alles näher heran, solange du eine Taste hältst, oder nach einem Druck. Mit dem Mausrad änderst du, wie nah."},
    {"How close", "Wie nah"},
    {"The field of view while zoomed: less is closer.", "Das Sichtfeld beim Zoomen: weniger ist näher."},
    {"Smooth zoom", "Weicher Übergang"},
    {"Change it with the mouse wheel", "Mit dem Mausrad ändern"},
    {"Your hotbar slot stays put while you zoom.", "Dein Hotbar-Slot bleibt beim Zoomen, wo er ist."},
    {"Wheel step", "Schritt des Mausrads"},
    {"Remember what the wheel set", "Merken, was das Mausrad eingestellt hat"},
    {"The next zoom starts where the last one ended.", "Der nächste Zoom beginnt, wo der letzte aufgehört hat."},
    {"Slow the mouse down while zoomed", "Maus beim Zoomen verlangsamen"},
    {"Mouse speed", "Maustempo"},
    {"100 % turns the picture as fast as without the zoom.", "100 % dreht das Bild so schnell wie ohne Zoom."},
};
static const i18n::Table table(german);
