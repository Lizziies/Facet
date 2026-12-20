#include "FreeLook.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "game/Camera.hpp"
#include "hook/Input.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <atomic>

namespace {

std::atomic<FreeLook*> instance{nullptr};
std::atomic<int> pickedFlKey{-1};
bool listeningFlKey = false;
constexpr const char* modes[] = {"Hold key", "Toggle key"};
constexpr const char* viewModes[] = {"3rd Person Back", "3rd Person Front"};

void onPickedFlKey(int vk) { pickedFlKey.store(vk, std::memory_order_release); }

}

FreeLook::FreeLook()
    : Module("FreeLook",
             "Look around your character in third person without changing the direction you walk or aim. "
             "Purely client-side, automatically restores your previous camera perspective when released.") {
    present("FreeLook", "Visual", "freelook", "Look around freely without turning your player.");
    instance.store(this, std::memory_order_release);
}

FreeLook::~FreeLook() {
    input::setActionKey(1, 0, true, false, nullptr);
    camera::setFreeLook(false, false, false, 1.f);
    if (listeningFlKey) {
        input::stopCapture(onPickedFlKey);
        listeningFlKey = false;
    }
    instance.store(nullptr, std::memory_order_release);
}

bool FreeLook::available() const { return camera::freeLookReady(); }
void FreeLook::work() { camera::checkFreeLook(); }
bool FreeLook::yields() const { return !client::facetFeel(); }

std::string FreeLook::yieldNote() const {
    return i18n::fmt("{} handles FreeLook, so Facet's FreeLook rests to avoid key conflicts.",
                     mainclient::name(client::mainChoice().main));
}

void FreeLook::syncState(bool active) {
    camera::setFreeLook(active, invertX_.load(std::memory_order_relaxed), invertY_.load(std::memory_order_relaxed),
                        float(sens_.load(std::memory_order_relaxed)) / 100.f,
                        viewMode_.load(std::memory_order_relaxed));
}

void FreeLook::syncKey() {
    const bool on = active();
    input::setActionKey(1, key_.load(std::memory_order_relaxed), holdMode_.load(std::memory_order_relaxed), on, [](bool st) {
        if (auto* fl = instance.load(std::memory_order_acquire)) fl->syncState(st);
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
    auto& s = settings();
    s["key"] = key_.load();
    s["holdMode"] = holdMode_.load();
    s["viewMode"] = viewMode_.load();
    s["invertX"] = invertX_.load();
    s["invertY"] = invertY_.load();
    s["sensitivity"] = sens_.load();
    saved();
    syncKey();
}

void FreeLook::drawSettings() {
    if (listeningFlKey) {
        int vk = pickedFlKey.exchange(-1, std::memory_order_acq_rel);
        if (vk >= 0) {
            listeningFlKey = false;
            if (vk > 0) {
                key_ = vk;
                save();
            }
        } else if (!input::capturingKey()) {
            listeningFlKey = false;
        }
    }

    std::string shown = listeningFlKey ? i18n::tr("Press a key …") : key_.load() ? theme::keyName(key_.load()) : i18n::tr("None");
    if (theme::buttonRow("FreeLook key", shown.c_str()) && !listeningFlKey) {
        pickedFlKey.store(-1, std::memory_order_relaxed);
        listeningFlKey = true;
        input::captureKey(onPickedFlKey);
    }

    int mode = holdMode_.load() ? 0 : 1;
    if (theme::chips("flMode", modes, mode)) {
        holdMode_ = mode == 0;
        save();
    }

    int vm = viewMode_.load();
    if (theme::chips("flView", viewModes, vm)) {
        viewMode_ = vm;
        save();
    }

    int sens = sens_;
    if (theme::slider("Orbit sensitivity", &sens, 25, 250, "%d %%")) {
        sens_ = sens;
        save();
    }

    bool ix = invertX_;
    if (theme::toggleRow("Invert horizontal axis", ix)) {
        invertX_ = !ix;
        save();
    }
    bool iy = invertY_;
    if (theme::toggleRow("Invert vertical axis", iy)) {
        invertY_ = !iy;
        save();
    }
    theme::hint("Default key is F when running solo. Releases cleanly when you open a screen or pause.");
}

static const i18n::Entry german[] = {
    {"Look around freely without turning your player.", "Frei umschauen, ohne deine Figur zu drehen."},
    {"Look around your character in third person without changing the direction you walk or aim. "
     "Purely client-side, automatically restores your previous camera perspective when released.",
     "Schau dich in der Third-Person frei um, ohne deine Lauf- oder Blickrichtung zu ändern. "
     "Rein clientseitig und stellt beim Loslassen automatisch deine vorherige Perspektive wieder her."},
    {"{} handles FreeLook, so Facet's FreeLook rests to avoid key conflicts.",
     "{} übernimmt FreeLook, deshalb ruht Facets FreeLook, um Tastenkonflikte zu vermeiden."},
    {"FreeLook key", "FreeLook-Taste"},
    {"3rd Person Back", "Hinten (3rd Person)"},
    {"3rd Person Front", "Vorne (3rd Person)"},
    {"Orbit sensitivity", "Kamera-Empfindlichkeit"},
    {"Invert horizontal axis", "Horizontale Achse umkehren"},
    {"Invert vertical axis", "Vertikale Achse umkehren"},
    {"Default key is F when running solo. Releases cleanly when you open a screen or pause.",
     "Standardtaste im Alleinbetrieb ist F. Löst sich sauber beim Öffnen eines Menüs oder Inventars."},
};
static const i18n::Table table(german);
