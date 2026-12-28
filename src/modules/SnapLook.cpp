#include "SnapLook.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Options.hpp"
#include "hook/Input.hpp"
#include "ui/Bind.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <atomic>

namespace {

std::atomic<SnapLook*> instance{nullptr};
std::atomic<int> view{0};
constexpr const char* modes[] = {"Hold key", "Press to toggle"};
constexpr const char* views[] = {"In front of you", "Behind you"};

void onState(bool on) {
    gameopts::setSnapPerspective(on ? (view.load(std::memory_order_relaxed) == 1 ? 1 : 2) : -1);
    static std::atomic<bool> told{false};
    if (on && !told.exchange(true)) logger::info("snaplook: on, perspective {}", view.load() == 1 ? 1 : 2);
}

}

SnapLook::SnapLook()
    : Module("Snaplook",
             "Hold a key to see yourself from the front, for a quick look behind you. The mouse still turns you as always.") {
    present("Snaplook", "Visual", "freelook", "Hold a key to look behind you.");
    warning_ = "Servers that forbid FreeLook, such as The Hive, may count Snaplook as well. Leave it off there.";
    instance.store(this, std::memory_order_release);
}

SnapLook::~SnapLook() {
    input::setActionKey(2, 0, true, false, nullptr);
    gameopts::setSnapPerspective(-1);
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
    settings()["key"] = key_.load();
    settings()["holdMode"] = holdMode_.load();
    saved();
    syncKey();
}

void SnapLook::drawSettings() {
    if (int vk = bind::holdRow(this, "Snaplook key"); vk > 0) {
        key_ = vk;
        save();
    }

    int mode = holdMode_.load() ? 0 : 1;
    if (theme::chips("snapMode", modes, mode)) {
        holdMode_ = mode == 0;
        save();
    }

    theme::gap();
    pick("Camera", "view", views, view_);
}

static const i18n::Entry german[] = {
    {"Hold a key to look behind you.", "Taste halten, nach hinten schauen."},
    {"{} handles the camera, so Facet's Snaplook rests to avoid key conflicts.",
     "{} steuert die Kamera, deshalb ruht Facets Snaplook, um Tastenkonflikte zu vermeiden."},
    {"Servers that forbid FreeLook, such as The Hive, may count Snaplook as well. Leave it off there.",
     "Server, die FreeLook verbieten, zum Beispiel The Hive, können Snaplook dazuzählen. Lass es dort aus."},
    {"Snaplook key", "Snaplook-Taste"},
    {"Hold a key to see yourself from the front, for a quick look behind you. The mouse still turns you as always.",
     "Halte eine Taste, um dich von vorne zu sehen, für einen schnellen Blick nach hinten. Die Maus dreht dich weiter wie "
     "immer."},
};
static const i18n::Table table(german);
