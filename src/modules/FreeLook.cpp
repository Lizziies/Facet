#include "FreeLook.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "game/Camera.hpp"
#include "game/Server.hpp"
#include "hook/Input.hpp"
#include "ui/Bind.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <atomic>

namespace {

std::atomic<FreeLook*> instance{nullptr};
constexpr const char* modes[] = {"Hold key", "Press to toggle"};
constexpr const char* viewModes[] = {"Behind you", "In front of you"};

}

FreeLook::FreeLook()
    : Module("FreeLook",
             "Look around yourself in third person without changing where you walk or aim. Letting go brings back the view "
             "you had.") {
    present("FreeLook", "Visual", "freelook", "Look around without turning.");
    warning_ = client::inGame() && !servers::ready()
                   ? "Some servers, such as The Hive, forbid FreeLook. Leave it off there."
                   : "Some servers forbid FreeLook. When Facet recognizes The Hive, it switches FreeLook off there by itself. That is no sure "
                     "protection from a ban, so leave it off yourself to be safe.";
    instance.store(this, std::memory_order_release);
}

FreeLook::~FreeLook() {
    input::setActionKey(1, 0, true, false, nullptr);
    camera::setFreeLook(false, false, false, 1.f);
    instance.store(nullptr, std::memory_order_release);
}

bool FreeLook::available() const { return camera::freeLookReady(); }
bool FreeLook::yields() const { return !client::facetFeel() || servers::forbids(name()); }

void FreeLook::work() {
    camera::checkFreeLook();
    if (const bool now = servers::forbids(name()); now != forbidden_) {
        forbidden_ = now;
        input::setActionKey(1, 0, true, false, nullptr);
        syncKey();
    }
}

std::string FreeLook::yieldNote() const {
    if (client::facetFeel())
        return i18n::fmt("{} forbids FreeLook, so it stays off here. Your own setting comes back when you leave.", servers::name());
    return i18n::fmt("{} handles FreeLook, so Facet's FreeLook rests to avoid key conflicts.",
                     mainclient::name(client::mainChoice().main));
}

void FreeLook::syncState(bool active) {
    camera::setFreeLook(active, invertX_.load(std::memory_order_relaxed), invertY_.load(std::memory_order_relaxed),
                        float(sens_.load(std::memory_order_relaxed)) / 100.f,
                        viewMode_.load(std::memory_order_relaxed));
}

bool FreeLook::refuses() const { return enabled() && available() && client::facetFeel() && servers::forbids(name()); }

void FreeLook::syncKey() {
    const bool on = active(), no = refuses();
    input::setActionKey(1, key_.load(std::memory_order_relaxed), no || holdMode_.load(std::memory_order_relaxed), on || no, [](bool st) {
        auto* fl = instance.load(std::memory_order_acquire);
        if (!fl) return;
        if (st && fl->refuses()) return modules::refuse(*fl);
        fl->syncState(st && fl->active());
    });
    if (!on) syncState(false);
}

void FreeLook::readSettings() {
    key_ = std::clamp(setting("key", int('F')), 0, 254);
    holdMode_ = setting("holdMode", true);
    viewMode_ = std::clamp(setting("viewMode", 0), 0, 1);
    invertX_ = setting("invertX", false);
    invertY_ = setting("invertY", false);
    sens_ = std::clamp(setting("sensitivity", 100), 25, 250);
    syncKey();
}

void FreeLook::onEnable() { syncKey(); }

void FreeLook::onDisable() {
    input::setActionKey(1, 0, true, false, nullptr);
    syncState(false);
}

void FreeLook::save() {
    settings()["key"] = key_.load();
    settings()["holdMode"] = holdMode_.load();
    saved();
    syncKey();
}

void FreeLook::drawSettings() {
    if (int vk = bind::holdRow(this, "FreeLook key"); vk > 0) {
        key_ = vk;
        save();
    }

    int mode = holdMode_.load() ? 0 : 1;
    if (theme::chips("flMode", modes, mode)) {
        holdMode_ = mode == 0;
        save();
    }

    theme::gap();
    pick("Camera", "viewMode", viewModes, viewMode_);
    number("Mouse speed", sens_, "sensitivity", 25, 250, "%d %%");

    const theme::Aside more("More");
    flag("Turn left and right around", invertX_, "invertX");
    flag("Turn up and down around", invertY_, "invertY");
}

static const i18n::Entry german[] = {
    {"Look around without turning.", "Umschauen, ohne dich zu drehen."},
    {"{} handles FreeLook, so Facet's FreeLook rests to avoid key conflicts.",
     "{} übernimmt FreeLook, deshalb ruht Facets FreeLook, um Tastenkonflikte zu vermeiden."},
    {"FreeLook key", "FreeLook-Taste"},
    {"Some servers, such as The Hive, forbid FreeLook. Leave it off there.",
     "Manche Server verbieten FreeLook, zum Beispiel The Hive. Lass es dort aus."},
    {"Some servers forbid FreeLook. When Facet recognizes The Hive, it switches FreeLook off there by itself. That is no sure protection from a "
     "ban, so leave it off yourself to be safe.",
     "Manche Server verbieten FreeLook. Erkennt Facet The Hive, schaltet es FreeLook dort von selbst aus. Sicher vor einem Bann "
     "schützt das nicht, also lass es dort am besten selbst aus."},
    {"{} forbids FreeLook, so it stays off here. Your own setting comes back when you leave.",
     "{} verbietet FreeLook, deshalb bleibt es hier aus. Danach gilt wieder deine eigene Einstellung."},
    {"Look around yourself in third person without changing where you walk or aim. Letting go brings back the view you had.",
     "Schau dich in der dritten Person um, ohne zu ändern, wohin du läufst oder zielst. Lässt du los, kommt deine vorherige "
     "Ansicht zurück."},
    {"Behind you", "Hinter dir"},
    {"In front of you", "Vor dir"},
    {"Turn left and right around", "Links und rechts umkehren"},
    {"Turn up and down around", "Oben und unten umkehren"},
};
static const i18n::Table table(german);
