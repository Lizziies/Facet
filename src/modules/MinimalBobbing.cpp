#include "MinimalBobbing.hpp"
#include "core/Client.hpp"
#include "core/Guard.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Camera.hpp"
#include "hook/Hook.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"

#include <atomic>

namespace {

// CameraBobSystem's walking bob: camera transform, entity, bob source, all in registers, nothing returned. It moves
// only the camera; the hand bobs in its own first-person pass and the hurt tilt is the system's other callback.
using BobFn = void (*)(uintptr_t, uintptr_t, uintptr_t);
BobFn original = nullptr;
// the system's other callback: the tilt while hurt (quartic in the hurt time, towards the hit) and while dying
BobFn originalHurt = nullptr;
bool installed = false;
bool hurtInstalled = false;
MinimalBobbing* self = nullptr;
std::atomic<bool> told{false};
std::atomic<bool> toldHurt{false};

void bob(uintptr_t camera, uintptr_t entity, uintptr_t source) {
    hook::Active active;
    bool skip = false;
    guard::call("minimal bobbing", [&] { skip = self && self->enabled() && !self->yields(); });
    if (!skip) return original(camera, entity, source);
    if (!told.exchange(true)) logger::info("minimal view bobbing: first camera bob skipped");
}

void hurt(uintptr_t camera, uintptr_t entity, uintptr_t source) {
    hook::Active active;
    bool skip = false;
    guard::call("minimal bobbing hurt", [&] { skip = self && self->enabled() && !self->yields() && self->hurtOff(); });
    if (!skip) return originalHurt(camera, entity, source);
    if (!toldHurt.exchange(true)) logger::info("minimal view bobbing: first hurt shake skipped");
}

}

MinimalBobbing::MinimalBobbing()
    : Module("Minimal View Bobbing",
             "Keeps the camera still while you walk, as if View Bobbing were off, but the hand and the item in first "
             "person still bob. Optionally also without the hurt shake and with a steady FOV. Needs View Bobbing on "
             "in Minecraft's video settings. Only changes what you see.") {
    present("Minimal View Bobbing", "Visual", "camera", "A still camera while the hand keeps bobbing.");
    self = this;
    const char* name = "CameraBobSystem::walk";
    // skipping a call is only safe on a function checked for this exact build
    const auto s = sigs::stats();
    uintptr_t fn = !s.game.empty() && s.game == s.matched ? sigs::address(name) : 0;
    if (!fn) {
        logger::warn("minimal view bobbing: no signature {} for minecraft {}, the module stays grey", name, s.game);
        return;
    }
    installed = hook::install(name, reinterpret_cast<void*>(fn), bob, &original);
    if (installed) logger::info("minimal view bobbing hook installed");
    const char* hurtName = "CameraBobSystem::hurt";
    if (uintptr_t at = sigs::address(hurtName)) {
        hurtInstalled = hook::install(hurtName, reinterpret_cast<void*>(at), hurt, &originalHurt);
        if (hurtInstalled) logger::info("minimal view bobbing: hurt shake hook installed");
    } else {
        logger::warn("minimal view bobbing: no signature {} for minecraft {}, the hurt shake stays", hurtName, s.game);
    }
}

bool MinimalBobbing::available() const {
#ifdef FACET_SHOTS
    return true;
#else
    return installed;
#endif
}

bool MinimalBobbing::yields() const { return client::mainChoice().main == mainclient::Kind::flarial; }

std::string MinimalBobbing::yieldNote() const {
    return i18n::tr("Flarial has its own Minimal View Bobbing, so Facet's rests while Flarial is the main client. Use "
                    "Flarial's.");
}

void MinimalBobbing::sync() { camera::setSteadyFov(active() && steadyFov_.load(std::memory_order_relaxed)); }

void MinimalBobbing::readSettings() {
    hurtOff_ = setting("hurt", true);
    steadyFov_ = setting("steadyFov", false);
    sync();
}

void MinimalBobbing::onEnable() { sync(); }
void MinimalBobbing::onDisable() { camera::setSteadyFov(false); }

void MinimalBobbing::drawSettings() {
#ifdef FACET_SHOTS
    const bool hurtReady = true;
#else
    const bool hurtReady = hurtInstalled;
#endif
    bool hurtOff = hurtOff_;
    if (theme::toggleRow("No hurt shake", hurtOff, hurtReady)) {
        hurtOff_ = !hurtOff;
        settings()["hurt"] = !hurtOff;
        saved();
    }
    theme::hint(hurtReady ? "The camera stays level when you take a hit, like OderSo's and Flarial's hurt cam "
                                "switch. The red flash of the hit stays."
                              : "Not available on this Minecraft version.");
    bool steady = steadyFov_;
    if (theme::toggleRow("Steady FOV", steady)) {
        steadyFov_ = !steady;
        settings()["steadyFov"] = !steady;
        saved();
        sync();
    }
    theme::hint("Keeps the field of view still while sprinting, with speed effects and while drawing a bow. The "
                "spyglass and Zoom still zoom.");
    theme::hint("Needs View Bobbing on in Minecraft's video settings. With it off, neither the camera nor the hand "
                "bobs.");
}

static const i18n::Entry german[] = {
    {"A still camera while the hand keeps bobbing.", "Ruhige Kamera, die Hand wippt weiter."},
    {"Keeps the camera still while you walk, as if View Bobbing were off, but the hand and the item in first person "
     "still bob. Optionally also without the hurt shake and with a steady FOV. Needs View Bobbing on in Minecraft's "
     "video settings. Only changes what you see.",
     "Hält die Kamera beim Laufen ruhig, als wäre View Bobbing aus, aber Hand und Item in der Ich-Perspektive wippen "
     "weiter. Auf Wunsch auch ohne Wackeln bei Treffern und mit ruhigem Sichtfeld. Braucht View Bobbing an in "
     "Minecrafts Videoeinstellungen. Ändert nur, was du siehst."},
    {"Flarial has its own Minimal View Bobbing, so Facet's rests while Flarial is the main client. Use Flarial's.",
     "Flarial hat ein eigenes Minimal View Bobbing, deshalb ruht das von Facet, solange Flarial der Hauptclient ist. "
     "Nimm das von Flarial."},
    {"Needs View Bobbing on in Minecraft's video settings. With it off, neither the camera nor the hand bobs.",
     "Braucht View Bobbing an in Minecrafts Videoeinstellungen. Ist es aus, wippen weder Kamera noch Hand."},
    {"No hurt shake", "Kein Wackeln bei Treffern"},
    {"The camera stays level when you take a hit, like OderSo's and Flarial's hurt cam switch. The red flash of the "
     "hit stays.",
     "Die Kamera bleibt gerade, wenn du getroffen wirst, wie der Hurt-Cam-Schalter von OderSo und Flarial. Das rote "
     "Aufblinken beim Treffer bleibt."},
    {"Not available on this Minecraft version.", "Auf dieser Minecraft-Version nicht verfügbar."},
    {"Steady FOV", "Ruhiges Sichtfeld"},
    {"Keeps the field of view still while sprinting, with speed effects and while drawing a bow. The spyglass and Zoom "
     "still zoom.",
     "Hält das Sichtfeld beim Sprinten, mit Speed-Effekten und beim Bogenspannen ruhig. Fernrohr und Zoom zoomen "
     "weiterhin."},
};
static const i18n::Table table(german);
