#include "SnapLook.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Options.hpp"
#include "hook/Input.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <atomic>

namespace {

std::atomic<SnapLook*> instance{nullptr};
std::atomic<int> view{0};
std::atomic<int> pickedKey{-1};
bool listening = false;
constexpr const char* modes[] = {"Hold key", "Toggle key"};
constexpr const char* views[] = {"From the front", "From behind"};

void onPicked(int vk) { pickedKey.store(vk, std::memory_order_release); }

void onState(bool on) {
    gameopts::setSnapPerspective(on ? (view.load(std::memory_order_relaxed) == 1 ? 1 : 2) : -1);
    static std::atomic<bool> told{false};
    if (on && !told.exchange(true)) logger::info("snaplook: on, perspective {}", view.load() == 1 ? 1 : 2);
}

}

SnapLook::SnapLook()
    : Module("Snaplook",
             "Hold a key to see yourself from the front, for a quick look behind you. Letting go brings back the view "
             "you had. The mouse still turns you as always.") {
    present("Snaplook", "Visual", "freelook", "Hold a key for a quick look behind you.");
    instance.store(this, std::memory_order_release);
}

SnapLook::~SnapLook() {
    input::setActionKey(2, 0, true, false, nullptr);
    gameopts::setSnapPerspective(-1);
    if (listening) {
        input::stopCapture(onPicked);
        listening = false;
    }
    instance.store(nullptr, std::memory_order_release);
}

bool SnapLook::available() const { return gameopts::perspectiveOverridable(); }
bool SnapLook::yields() const { return !client::facetFeel(); }

std::string SnapLook::yieldNote() const {
    return i18n::fmt("{} handles the camera, so Facet's Snaplook rests to avoid key conflicts.",
                     mainclient::name(client::mainChoice().main));
}

void SnapLook::syncKey() {
    view.store(view_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    const bool on = active();
    input::setActionKey(2, key_.load(std::memory_order_relaxed), holdMode_.load(std::memory_order_relaxed), on, onState);
    if (!on) gameopts::setSnapPerspective(-1);
}

void SnapLook::readSettings() {
    key_ = std::clamp(setting("key", int('V')), 0, 254);
    holdMode_ = setting("holdMode", true);
    view_ = std::clamp(setting("view", 0), 0, 1);
    syncKey();
}

void SnapLook::onEnable() { syncKey(); }

void SnapLook::onDisable() {
    input::setActionKey(2, 0, true, false, nullptr);
    gameopts::setSnapPerspective(-1);
}

void SnapLook::save() {
    auto& s = settings();
    s["key"] = key_.load();
    s["holdMode"] = holdMode_.load();
    s["view"] = view_.load();
    saved();
    syncKey();
}

void SnapLook::drawSettings() {
    if (listening) {
        int vk = pickedKey.exchange(-1, std::memory_order_acq_rel);
        if (vk >= 0) {
            listening = false;
            if (vk > 0) {
                key_ = vk;
                save();
            }
        } else if (!input::capturingKey()) {
            listening = false;
        }
    }

    std::string shown = listening ? i18n::tr("Press a key …") : key_.load() ? theme::keyName(key_.load()) : i18n::tr("None");
    if (theme::buttonRow("Snaplook key", shown.c_str()) && !listening) {
        pickedKey.store(-1, std::memory_order_relaxed);
        listening = true;
        input::captureKey(onPicked);
    }

    int mode = holdMode_.load() ? 0 : 1;
    if (theme::chips("snapMode", modes, mode)) {
        holdMode_ = mode == 0;
        save();
    }

    int v = view_.load();
    if (theme::chips("snapView", views, v)) {
        view_ = v;
        save();
    }
    theme::hint("From the front shows your face, like the game's second camera view; from behind is the first third "
                "person view. Default key is V when running solo. It lets go when you open a screen or pause.");
}

static const i18n::Entry german[] = {
    {"Hold a key to see yourself from the front, for a quick look behind you. Letting go brings back the view "
     "you had. The mouse still turns you as always.",
     "Halte eine Taste, um dich von vorne zu sehen, für einen schnellen Blick nach hinten. Beim Loslassen kommt deine "
     "vorherige Ansicht zurück. Die Maus dreht dich weiter wie immer."},
    {"Hold a key for a quick look behind you.", "Taste halten für einen schnellen Blick nach hinten."},
    {"{} handles the camera, so Facet's Snaplook rests to avoid key conflicts.",
     "{} steuert die Kamera, deshalb ruht Facets Snaplook, um Tastenkonflikte zu vermeiden."},
    {"Snaplook key", "Snaplook-Taste"},
    {"From the front", "Von vorne"},
    {"From behind", "Von hinten"},
    {"From the front shows your face, like the game's second camera view; from behind is the first third "
     "person view. Default key is V when running solo. It lets go when you open a screen or pause.",
     "Von vorne zeigt dein Gesicht wie die zweite Kameraansicht des Spiels, von hinten ist die erste Third-Person-"
     "Ansicht. Standardtaste im Alleinbetrieb ist V. Es lässt los, wenn du ein Menü öffnest oder pausierst."},
};
static const i18n::Table table(german);
