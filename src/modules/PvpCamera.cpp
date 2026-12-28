#include "PvpCamera.hpp"
#include "Scene.hpp"
#include "core/Client.hpp"
#include "core/Guard.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Camera.hpp"
#include "game/Memory.hpp"
#include "game/PoseMath.hpp"
#include "hook/Hook.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

namespace {

// CameraBobSystem's walking bob: camera transform, entity, bob source, all in registers, nothing returned. It moves
// only the camera; the hand bobs in its own first-person pass and the hurt tilt is the system's other callback.
using BobFn = void (*)(uintptr_t, uintptr_t, uintptr_t);
BobFn original = nullptr;
// the system's other callback: the tilt while hurt (quartic in the hurt time, towards the hit) and while dying
BobFn originalHurt = nullptr;
bool installed = false;
bool hurtInstalled = false;
int poseAt = -1;
PvpCamera* self = nullptr;

// Lets the game move the camera and then takes back what the player doesn't want of it.
void soften(BobFn call, uintptr_t camera, uintptr_t entity, uintptr_t source, float left) {
    pose::Pose before, after, now;
    const bool known = poseAt >= 0 && mem::read(camera + uintptr_t(poseAt), before) && pose::sane(before);
    // without a pose to work on it is all or nothing
    if (!known && left < 0.5f) return;
    call(camera, entity, source);
    if (!known) return;
    guard::call("pvp camera", [&] {
        if (mem::read(camera + uintptr_t(poseAt), after) && pose::part(before, after, left, now))
            mem::writeLive(camera + uintptr_t(poseAt), now);
    });
}

void bob(uintptr_t camera, uintptr_t entity, uintptr_t source) {
    hook::Active active;
    float left = 1.f;
    guard::call("minimal bobbing", [&] { left = self ? self->walkLeft() : 1.f; });
    if (left >= 1.f) return original(camera, entity, source);
    static std::atomic<bool> told{false};
    logger::once(told, "minimal view bobbing: first camera bob skipped");
    if (left > 0.f) soften(original, camera, entity, source, left);
}

void hurt(uintptr_t camera, uintptr_t entity, uintptr_t source) {
    hook::Active active;
    float left = 1.f;
    guard::call("minimal bobbing hurt", [&] { left = self ? self->hurtLeft() : 1.f; });
    if (left >= 1.f) return originalHurt(camera, entity, source);
    static std::atomic<bool> told{false};
    logger::once(told, "minimal view bobbing: first hurt shake skipped");
    if (left > 0.f) soften(originalHurt, camera, entity, source, left);
}

struct Preset {
    const char* name;
    int walk, hurt, fast, bow;
};
constexpr Preset presets[] = {{"PvP", 0, 0, 0, 0}, {"Still camera", 0, 0, 100, 100}, {"Calm", 30, 25, 40, 60},
                               {"As in Minecraft", 100, 100, 100, 100}};
constexpr const char* moments[] = {"Walking", "Sprinting", "Drawing a bow", "Being hit"};

}

PvpCamera::PvpCamera()
    : Module("Minimal View Bobbing",
             "Sets how much the camera moves in a fight, from nothing at all to exactly like Minecraft. It only changes what "
             "you see.") {
    present("PvP Camera", "Visual", "camera", "Less bobbing, less hit shake.");
    self = this;
    const char* name = "CameraBobSystem::walk";
    // skipping a call is only safe on a function checked for this exact build
    const auto s = sigs::stats();
    uintptr_t fn = !s.game.empty() && s.game == s.matched ? sigs::address(name) : 0;
    if (!fn) {
        logger::warn("minimal view bobbing: no signature {} for minecraft {}, the module stays grey", name, s.game);
        return;
    }
    poseAt = int(sigs::offset("camera.pose", -1));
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

bool PvpCamera::available() const {
#ifdef FACET_SHOTS
    return true;
#else
    return installed;
#endif
}

bool PvpCamera::yields() const { return client::mainChoice().main == mainclient::Kind::flarial; }

std::string PvpCamera::yieldNote() const {
    return i18n::tr("Flarial has its own Minimal View Bobbing and No Hurt Cam, so PvP Camera rests while Flarial is the main "
                    "client. Use Flarial's.");
}

float PvpCamera::left(const std::atomic<int>& percent) const {
    return enabled() && !yields() ? float(percent.load(std::memory_order_relaxed)) / 100.f : 1.f;
}

void PvpCamera::sync() { camera::setFovEffects(active() && (fast_ < 100 || bow_ < 100), float(fast_) / 100.f, float(bow_) / 100.f); }

void PvpCamera::readSettings() {
    auto part = [&](const char* key, int usual) { return std::clamp(setting(key, usual), 0, 100); };
    // up to 0.4.0 the hurt shake and the steady field of view were switches
    const int fov = setting("steadyFov", false) ? 0 : 100;
    walk_ = part("walkLeft", 0);
    hurt_ = part("hurtLeft", setting("hurt", true) ? 0 : 100);
    fast_ = part("sprintLeft", fov);
    bow_ = part("bowLeft", fov);
    sync();
}

void PvpCamera::store() {
    auto& s = settings();
    s["walkLeft"] = walk_.load();
    s["hurtLeft"] = hurt_.load();
    s["sprintLeft"] = fast_.load();
    s["bowLeft"] = bow_.load();
    s.erase("hurt");
    s.erase("steadyFov");
    saved();
    sync();
}

void PvpCamera::onEnable() { sync(); }
void PvpCamera::onDisable() { camera::setFovEffects(false, 1.f, 1.f); }

void PvpCamera::preview() {
    const float t = scene::loop(scene::momentSeconds * float(scene::MomentCount));
    scene::Look mine;
    mine.walk = float(walk_) / 100.f;
    mine.hurt = float(hurt_) / 100.f;
    mine.fast = float(fast_) / 100.f;
    mine.bow = float(bow_) / 100.f;
    scene::pair(scene::fight(t), mine, moments[scene::momentAt(t)]);
}

void PvpCamera::drawSettings() {
#ifdef FACET_SHOTS
    const bool hurtReady = true;
#else
    const bool hurtReady = settable(hurtInstalled);
#endif
    preview();
    std::array<const char*, std::size(presets)> names{};
    int picked = -1;
    for (int i = 0; i < int(std::size(presets)); i++) {
        const Preset& p = presets[i];
        names[size_t(i)] = p.name;
        if (walk_ == p.walk && hurt_ == p.hurt && fast_ == p.fast && bow_ == p.bow) picked = i;
    }
    if (theme::chips("preset", names, picked)) {
        const Preset& p = presets[picked];
        walk_ = p.walk;
        hurt_ = p.hurt;
        fast_ = p.fast;
        bow_ = p.bow;
        store();
    }
    theme::gap(4.f);
    auto slide = [&](const char* label, std::atomic<int>& v) {
        int value = v;
        if (!theme::slider(label, &value, 0, 100, "%d %%", true)) return;
        v = value;
        store();
    };
    theme::heading("Camera");
    slide("Bobbing while walking", walk_);
    theme::tooltip("Needs View Bobbing on in Minecraft's video settings. Your hand keeps bobbing.");
    if (hurtReady) {
        slide("Tilt when you are hit", hurt_);
        theme::tooltip("The red flash of a hit stays.");
    } else {
        theme::hint("The tilt when you are hit can't be changed on this Minecraft version.");
    }
    theme::heading("Field of view");
    if (client::facetFeel()) {
        slide("Wider while sprinting", fast_);
        theme::tooltip("Speed effects count as sprinting.");
        slide("Closer while drawing a bow", bow_);
        theme::tooltip("The spyglass and Zoom still zoom.");
    } else {
        theme::hint("Your main client leads the field of view. Set Camera & input to Facet in the launcher to use these.");
    }
}

static const i18n::Entry german[] = {
    {"Less bobbing, less hit shake.", "Weniger Wippen, weniger Wackeln."},
    {"Flarial has its own Minimal View Bobbing and No Hurt Cam, so PvP Camera rests while Flarial is the main client. Use "
     "Flarial's.",
     "Flarial hat ein eigenes Minimal View Bobbing und No Hurt Cam, deshalb ruht PvP Camera, solange Flarial der "
     "Main-Client ist. Nimm die von Flarial."},
    {"PvP", "PvP"},
    {"Still camera", "Stille Kamera"},
    {"Calm", "Ruhig"},
    {"Walking", "Laufen"},
    {"Sprinting", "Sprinten"},
    {"Drawing a bow", "Bogen spannen"},
    {"Being hit", "Treffer"},
    {"Camera", "Kamera"},
    {"Bobbing while walking", "Wippen beim Laufen"},
    {"Tilt when you are hit", "Kippen bei einem Treffer"},
    {"The tilt when you are hit can't be changed on this Minecraft version.",
     "Das Kippen bei einem Treffer lässt sich auf dieser Minecraft-Version nicht ändern."},
    {"Wider while sprinting", "Weiter beim Sprinten"},
    {"Closer while drawing a bow", "Näher beim Bogenspannen"},
    {"Your main client leads the field of view. Set Camera & input to Facet in the launcher to use these.",
     "Dein Main-Client führt das Sichtfeld. Stell im Launcher Kamera & Eingabe auf Facet, um das zu nutzen."},
    {"Sets how much the camera moves in a fight, from nothing at all to exactly like Minecraft. It only changes what you see.",
     "Stellt ein, wie stark sich die Kamera im Kampf bewegt, von gar nicht bis genau wie in Minecraft. Das ändert nur, was du "
     "siehst."},
    {"Needs View Bobbing on in Minecraft's video settings. Your hand keeps bobbing.",
     "Braucht View Bobbing an in Minecrafts Videoeinstellungen. Deine Hand wippt weiter."},
    {"The red flash of a hit stays.", "Das rote Aufblinken bei einem Treffer bleibt."},
    {"Speed effects count as sprinting.", "Tempo-Effekte zählen als Sprinten."},
    {"The spyglass and Zoom still zoom.", "Fernrohr und Zoom zoomen weiterhin."},
};
static const i18n::Table table(german);
