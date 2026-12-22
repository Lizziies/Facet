#include "Camera.hpp"
#include "ClientInstance.hpp"
#include "Ecs.hpp"
#include "Equipment.hpp"
#include "Memory.hpp"
#include "Options.hpp"
#include "core/Client.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "hook/Hook.hpp"
#include "hook/Input.hpp"
#include "modules/FovMotion.hpp"
#include "sig/Sigs.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <utility>

namespace camera {

namespace {

using Clock = std::chrono::steady_clock;
using GetFovFn = float (*)(uintptr_t, float, bool);
using RenderCurrentFn = void (*)(uintptr_t, uintptr_t, uintptr_t);
using ApplyTurnDeltaFn = void (*)(uintptr_t, const float*);
using DirectLookFn = void (*)(uintptr_t, float*);
using SyncFn = void (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);

GetFovFn oGetFov = nullptr;
RenderCurrentFn oRenderCurrent = nullptr;
ApplyTurnDeltaFn oApplyTurnDelta = nullptr;
DirectLookFn oDirectLook = nullptr;
SyncFn oSync = nullptr;

bool fovInstalled = false;
bool renderInstalled = false;
bool turnDeltaInstalled = false;
bool directLookInstalled = false;
bool syncInstalled = false;

std::atomic<ULONGLONG> lastLookAt{0};
std::atomic<bool> bowScaledReported{false};
std::atomic<bool> bowScalingOn{false};
std::atomic<bool> observedTurn{false};
std::atomic<ULONGLONG> lastNonZeroTurnMs{0};
std::atomic<ULONGLONG> lastDeviceScaleMs{0};

std::atomic<uintptr_t> lastLrp{0};
std::atomic<int> offLrpOrigin{-1};
std::atomic<int> offGameRendererClient{-1};
std::atomic<int> offLevelRendererLrp{-1};

// FOV Changer state
std::atomic<bool> fovOn{false};
std::atomic<float> fovBase{90.f};
std::atomic<bool> fovDynamic{true};
// Minimal View Bobbing's steady FOV: sprint, speed and bow changes are dropped, the spyglass is kept
std::atomic<bool> steadyFov{false};

// View Model optional item FOV
std::atomic<bool> itemFovOn{false};
std::atomic<float> itemFovVal{70.f};

// Smooth FOV state
std::atomic<bool> smoothOn{false};
std::atomic<int> smoothMs{90};
std::atomic<bool> smoothTurning{false};
std::atomic<int> smoothDegrees{2};
std::atomic<unsigned> smoothGen{0};

// Zoom state
std::atomic<bool> zoomActive{false};
std::atomic<float> zoomTarget{30.f};
std::atomic<bool> zoomSmooth{true};
std::atomic<int> zoomSmoothMs{80};
std::atomic<float> zoomRatio{1.f};

// FreeLook: the camera turns with the mouse as usual while the player keeps its rotation. Releasing puts each camera's
// look back where it was before the player follows the camera again, so the player never turns.
std::atomic<bool> flActive{false};
std::atomic<bool> flReleasing{false};
std::atomic<ULONGLONG> flReleaseAt{0};
std::atomic<float> flScaleX{1.f};
std::atomic<float> flScaleY{1.f};
struct Look {
    uintptr_t at = 0;
    float yaw = 0.f;
    float pitch = 0.f;
};
std::mutex flLock;
std::array<Look, 4> flSaved{};

float stepSmooth(float value, uintptr_t camera, float dt) {
    static thread_local fov::Filter filter;
    static thread_local uintptr_t owner = 0;
    static thread_local unsigned seen = 0;
    unsigned gen = smoothGen.load(std::memory_order_acquire);
    if (ui::capturing() || !input::gameMouse()) {
        filter.ready = false;
        return value;
    }
    if (owner != camera || gen != seen) {
        filter.ready = false;
        owner = camera;
        seen = gen;
    }
    int deg = smoothTurning.load(std::memory_order_relaxed) ? smoothDegrees.load(std::memory_order_relaxed) : 0;
    return filter.step(value, dt, fov::position.load(std::memory_order_relaxed), smoothMs.load(std::memory_order_relaxed), deg);
}

float getFovDetour(uintptr_t lrp, float partial, bool world) {
    hook::Active active;
    float value = oGetFov(lrp, partial, world);
    lastLrp.store(lrp, std::memory_order_relaxed);
    // Hand and UI passes pass world == false with a fixed base of 70.
    if (!world) {
        if (itemFovOn.load(std::memory_order_relaxed))
            return std::clamp(itemFovVal.load(std::memory_order_relaxed), 45.f, 120.f);
        return value;
    }
    if (!client::facetFeel()) return value;
    guard::call("camera getFov", [&] {
        static thread_local Clock::time_point last = Clock::now();
        auto now = Clock::now();
        float dt = std::clamp(std::chrono::duration<float>(now - last).count(), 0.f, 0.25f);
        last = now;

        float vanilla = value;
        // sprint and speed raise the FOV up to about 1.3 times the option, a bow lowers it to 0.85 times; the
        // spyglass goes down to a tenth, so only changes inside that band count as movement
        const bool steady = steadyFov.load(std::memory_order_relaxed);
        if (steady) {
            float opt = gameopts::fovValue();
            if (opt >= 30.f && opt <= 120.f) {
                float ratio = vanilla / opt;
                static std::atomic<bool> told{false};
                if (std::fabs(ratio - 1.f) > 0.02f && ratio >= 0.78f && ratio <= 1.5f)
                    logger::once(told, "minimal view bobbing: field of view held steady");
                if (ratio >= 0.78f && ratio <= 1.5f) value = vanilla = opt;
            }
        }
        // 1. FOV Changer
        if (fovOn.load(std::memory_order_relaxed)) {
            float want = std::clamp(fovBase.load(std::memory_order_relaxed), 30.f, 160.f);
            if (fovDynamic.load(std::memory_order_relaxed)) {
                float opt = gameopts::fovValue();
                if (opt >= 30.f && opt <= 120.f) {
                    float ratio = std::clamp(vanilla / opt, 0.5f, 1.8f);
                    value = std::clamp(want * ratio, 10.f, 170.f);
                } else {
                    value = want;
                }
            } else {
                value = want;
            }
            static std::atomic<bool> told{false};
            logger::once(told, "fov changer: {:.0f} instead of {:.0f}", value, vanilla);
        }

        // 2. Smooth FOV (bypassed while zoomed so zoom stays snappy)
        const bool zoomed = zoomActive.load(std::memory_order_relaxed);
        if (smoothOn.load(std::memory_order_relaxed) && !zoomed) {
            const float before = value;
            if (value > 125.f) {
                float shift = value - 110.f;
                value = stepSmooth(value - shift, lrp, dt) + shift;
            } else {
                value = stepSmooth(value, lrp, dt);
            }
            static std::atomic<bool> told{false};
            if (std::fabs(value - before) > 0.1f) logger::once(told, "smooth fov: first change eased");
        }

        // 3. Zoom
        if (zoomed) {
            static std::atomic<bool> told{false};
            logger::once(told, "zoom: first zoom, to {:.0f}", zoomTarget.load(std::memory_order_relaxed));
        }
        static thread_local float curZoomFov = -1.f;
        const float target = zoomed ? std::clamp(zoomTarget.load(std::memory_order_relaxed), 5.f, 90.f) : value;
        if (curZoomFov < 0.f || !zoomSmooth.load(std::memory_order_relaxed)) {
            curZoomFov = target;
        } else {
            float tau = std::max(0.005f, float(zoomSmoothMs.load(std::memory_order_relaxed)) * 0.001f);
            float alpha = 1.f - std::exp(-dt / tau);
            curZoomFov += (target - curZoomFov) * alpha;
            if (!zoomed && std::fabs(curZoomFov - value) < 0.05f) curZoomFov = value;
        }
        value = std::clamp(curZoomFov, 5.f, 170.f);
        float denom = std::max(10.f, vanilla);
        zoomRatio.store(std::clamp(value / denom, 0.05f, 1.f), std::memory_order_relaxed);
    });
    return value;
}

// where the player looks: pitch, yaw and both of the tick before, and the head's yaw with that of the tick before
struct Stance {
    uintptr_t bodyAt = 0, headAt = 0;
    float body[4]{}, head[2]{};
};

Stance stanceOf(uintptr_t player) {
    const game::Ref self = equip::refOf(player);
    const auto l = ecs::layout();
    const auto at = [&](uint32_t hash, const char* stride) {
        return ecs::component(l, ecs::pool(l, self.registry, hash), self.id, sigs::offset(stride));
    };
    Stance s;
    s.bodyAt = at(ecs::typeHash("ActorRotationComponent"), "ActorRotationComponent");
    s.headAt = at(ecs::typeHash("ActorHeadRotationComponent"), "ActorHeadRotationComponent");
    if (!s.bodyAt || !mem::read(s.bodyAt, s.body)) s.bodyAt = 0;
    if (!s.headAt || !mem::read(s.headAt, s.head)) s.headAt = 0;
    return s;
}

void keep(const Stance& s) {
    if (s.bodyAt) mem::writeLive(s.bodyAt, s.body);
    if (s.headAt) mem::writeLive(s.headAt, s.head);
}

void turn(uintptr_t player, const float* delta) {
    // Prefer the final float delta only once the game has actually called this path with a real
    // non-zero turn. A {0, 0} initialization call must not disable the RawInput/GameInput scaling.
    alignas(8) float turn[2]{};
    bool valid = false;
    guard::call("applyTurnDelta read", [&] {
        if (mem::read(uintptr_t(delta), turn) && std::isfinite(turn[0]) && std::isfinite(turn[1])) valid = true;
    });
    const bool nonZero = valid && (turn[0] != 0.f || turn[1] != 0.f);
    const ULONGLONG now = GetTickCount64();
    const bool wasObserved = observedTurn.load(std::memory_order_acquire);
    if (nonZero) {
        lastNonZeroTurnMs.store(now, std::memory_order_relaxed);
        if (!wasObserved) observedTurn.store(true, std::memory_order_release);
    }
    const bool newObserved = wasObserved || nonZero;
    const bool bowOn = bowScalingOn.load(std::memory_order_relaxed);
    const ULONGLONG lastTurn = lastNonZeroTurnMs.load(std::memory_order_relaxed);
    const bool recentTurn = nonZero || (lastTurn && now - lastTurn <= 500);
    const bool usingTurn = bowOn && newObserved && recentTurn;
    // each device-side scale covers one turn, so the frame after it is scaled here in full again
    const ULONGLONG lastDevice = nonZero ? lastDeviceScaleMs.exchange(0, std::memory_order_relaxed) : 0;
    const bool deviceScaled = lastDevice && now - lastDevice <= 20;

    float scale = 1.f;
    if (!newObserved) {
        // No non-zero turn through this path yet: the device hooks already scaled the movement.
        scale = deviceScaled ? 1.f : (bowOn ? input::mouseScale() : input::zoomScale());
    } else if (usingTurn) {
        // Both zoom and bow are scaled here; the device hooks skip bow while this path is in use.
        scale = deviceScaled ? input::zoomScale() : input::mouseScale();
    } else if (bowOn) {
        // Bow scaling ran on the device path; this call only adds zoom.
        scale = deviceScaled ? input::zoomScale() : input::mouseScale();
    } else {
        scale = input::zoomScale();
    }
    if (std::fabs(scale - 1.f) <= 0.001f) return oApplyTurnDelta(player, delta);

    alignas(8) float scaled[2]{};
    bool ok = false;
    guard::call("applyTurnDelta scale", [&] {
        if (!valid) return;
        scaled[0] = turn[0];
        scaled[1] = turn[1];
        if (bowOn && nonZero) reportBowMotion("applyTurnDelta");
        scaled[0] *= scale;
        scaled[1] *= scale;
        ok = true;
    });
    oApplyTurnDelta(player, ok ? scaled : delta);
}

// The mouse's way to the cameras: the game queues the turn for every camera and turns the player's head in the same
// call, so FreeLook lets it run and puts the player back.
void applyTurnDeltaDetour(uintptr_t player, const float* delta) {
    hook::Active active;
    if (!delta) return oApplyTurnDelta(player, delta);
    if (!flActive.load(std::memory_order_acquire) && !flReleasing.load(std::memory_order_acquire)) return turn(player, delta);
    Stance before;
    guard::call("freelook stance", [&] { before = stanceOf(player); });
    turn(player, delta);
    guard::call("freelook hold", [&] { keep(before); });
}

void finishRelease() {
    {
        std::scoped_lock g(flLock);
        flSaved.fill({});
    }
    flReleasing.store(false, std::memory_order_release);
    gameopts::setPerspectiveOverride(-1);
}

// CameraDirectLookSystem: adds the pending yaw (+8) to the yaw (+0) and builds the camera's orientation (camera +0x38)
// from yaw and pitch (+4), in radians. The mouse reaches it through the look input systems.
void directLookDetour(uintptr_t cam, float* look) {
    hook::Active hold;
    const bool active = flActive.load(std::memory_order_acquire);
    const bool releasing = flReleasing.load(std::memory_order_acquire);
    if (!look || (!active && !releasing)) return oDirectLook(cam, look);
    bool left = true, turned = false;
    guard::call("freelook look", [&] {
        float v[3];
        if (!mem::read(uintptr_t(look), v) || !std::isfinite(v[0]) || !std::isfinite(v[1])) return;
        Look back{};
        {
            std::scoped_lock g(flLock);
            Look* hit = nullptr;
            Look* empty = nullptr;
            for (auto& each : flSaved) {
                if (each.at == uintptr_t(look)) hit = &each;
                else if (!each.at && !empty) empty = &each;
            }
            if (active && !hit && empty) *empty = {uintptr_t(look), v[0], v[1]};
            turned = hit && (v[2] != 0.f || v[1] != hit->pitch);
            if (!active && hit) {
                back = *hit;
                hit->at = 0;
            }
            left = std::any_of(flSaved.begin(), flSaved.end(), [](const Look& each) { return each.at != 0; });
        }
        if (back.at) {
            const float put[3]{back.yaw, back.pitch, 0.f};
            mem::writeLive(uintptr_t(look), put);
        }
    });
    oDirectLook(cam, look);
    if (active) {
        lastLookAt.store(GetTickCount64(), std::memory_order_release);
        static std::atomic<bool> told{false};
        if (turned) logger::once(told, "freelook: the camera turns with the mouse");
    }
    if (!active && releasing && !left) {
        finishRelease();
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) logger::info("freelook: camera back at the player's view");
    }
}

// UpdatePlayerFromCamera: turns the local player to its camera's orientation (camera +0x38) every tick
void syncDetour(uintptr_t camera, uintptr_t mode, uintptr_t actor, uintptr_t a4) {
    hook::Active hold;
    if (flActive.load(std::memory_order_acquire) || flReleasing.load(std::memory_order_acquire)) {
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) logger::info("freelook: the player keeps its rotation while looking around");
        return;
    }
    oSync(camera, mode, actor, a4);
}

void renderCurrentDetour(uintptr_t renderer, uintptr_t screenCtx, uintptr_t a3) {
    hook::Active active;
    guard::call("camera renderCurrent", [&] {
        int cOff = offGameRendererClient.load(std::memory_order_relaxed);
        if (renderer && cOff >= 0) {
            if (uintptr_t ci = mem::pointer(renderer + uintptr_t(cOff))) gameclient::see(ci);
        }
    });
    oRenderCurrent(renderer, screenCtx, a3);
}

} // namespace

void init() {
    if (!sigs::exact()) {
        auto s = sigs::stats();
        if (!s.game.empty()) logger::info("camera: no entry for exactly minecraft {}, FOV and camera modules stay grey", s.game);
        return;
    }
    offLrpOrigin.store(sigs::offset("lrp.origin", -1), std::memory_order_relaxed);
    offGameRendererClient.store(sigs::offset("gameRenderer.client", -1), std::memory_order_relaxed);
    offLevelRendererLrp.store(sigs::offset("levelRenderer.player", -1), std::memory_order_relaxed);

    if (uintptr_t fn = sigs::address("CameraDirectLookSystem::apply")) {
        directLookInstalled = hook::create("CameraDirectLookSystem::apply", reinterpret_cast<void*>(fn),
                                           directLookDetour, &oDirectLook);
    }
    if (uintptr_t fn = sigs::address("UpdatePlayerFromCamera::apply")) {
        syncInstalled = hook::create("UpdatePlayerFromCamera::apply", reinterpret_cast<void*>(fn), syncDetour, &oSync);
    }
    if (uintptr_t fn = sigs::address("LevelRendererPlayer::getFov")) {
        fovInstalled = hook::create("LevelRendererPlayer::getFov", reinterpret_cast<void*>(fn), getFovDetour, &oGetFov);
    }
    if (uintptr_t fn = sigs::address("LocalPlayer::applyTurnDelta")) {
        turnDeltaInstalled = hook::create("LocalPlayer::applyTurnDelta", reinterpret_cast<void*>(fn),
                                          applyTurnDeltaDetour, &oApplyTurnDelta);
    }
    if (uintptr_t fn = sigs::address("GameRenderer::renderCurrentGame")) {
        renderInstalled = hook::create("GameRenderer::renderCurrentGame", reinterpret_cast<void*>(fn), renderCurrentDetour, &oRenderCurrent);
    }
    logger::info("camera: ready (fov {}, turnDelta {}, look {}, player sync {})", fovInstalled, turnDeltaInstalled,
                 directLookInstalled, syncInstalled);
}

bool fovHooked() { return fovInstalled; }
bool turnDeltaHooked() { return turnDeltaInstalled; }
bool turnDeltaObserved() { return observedTurn.load(std::memory_order_acquire); }

bool freeLookReady() { return directLookInstalled && syncInstalled && turnDeltaInstalled && gameopts::thirdPersonAvailable(); }

void checkFreeLook() {
    const ULONGLONG now = GetTickCount64();
    if (flReleasing.load(std::memory_order_acquire) && now > flReleaseAt.load(std::memory_order_acquire) + 300) {
        finishRelease();
        logger::warn("freelook: released without the camera looking back");
        return;
    }
    if (freeLooking() && now > lastLookAt.load(std::memory_order_acquire) + 1500) {
        setFreeLook(false, false, false, 1.f);
        logger::warn("freelook: no camera turned with the mouse, released");
    }
}

void setFovOverride(const FovOverride& cfg) {
    fovOn.store(cfg.enabled, std::memory_order_relaxed);
    fovBase.store(cfg.baseFov, std::memory_order_relaxed);
    fovDynamic.store(cfg.keepDynamic, std::memory_order_relaxed);
}

void setItemFov(bool enabled, float fov) {
    itemFovVal.store(std::clamp(fov, 45.f, 120.f), std::memory_order_relaxed);
    itemFovOn.store(enabled, std::memory_order_release);
}

void setSmoothFov(const SmoothCfg& cfg) {
    smoothOn.store(cfg.enabled, std::memory_order_relaxed);
    smoothMs.store(cfg.smoothMs, std::memory_order_relaxed);
    smoothTurning.store(cfg.turning, std::memory_order_relaxed);
    smoothDegrees.store(cfg.degrees, std::memory_order_relaxed);
    fov::tracking.store(cfg.enabled && cfg.turning && cfg.degrees > 0, std::memory_order_relaxed);
}

void setSteadyFov(bool on) { steadyFov.store(on, std::memory_order_relaxed); }

void resetSmoothFov() { smoothGen.fetch_add(1, std::memory_order_release); }

void setZoom(const ZoomState& cfg) {
    zoomActive.store(cfg.active, std::memory_order_relaxed);
    zoomTarget.store(cfg.targetFov, std::memory_order_relaxed);
    zoomSmooth.store(cfg.smooth, std::memory_order_relaxed);
    zoomSmoothMs.store(cfg.smoothMs, std::memory_order_relaxed);
}

float currentZoomRatio() { return zoomRatio.load(std::memory_order_relaxed); }

void noteDeviceScale() { lastDeviceScaleMs.store(GetTickCount64(), std::memory_order_relaxed); }

void reportBowMotion(const char* channel) {
    if (bowScalingOn.load(std::memory_order_relaxed) && input::bowScale() != 1.f &&
        !bowScaledReported.load(std::memory_order_relaxed) && !bowScaledReported.exchange(true))
        logger::info("bow sensitivity: scaled mouse movement ({})", channel ? channel : "unknown");
}
bool bowUsesTurn() {
    if (!bowScalingOn.load(std::memory_order_relaxed)) return false;
    if (!observedTurn.load(std::memory_order_acquire)) return false;
    ULONGLONG last = lastNonZeroTurnMs.load(std::memory_order_relaxed);
    return last && GetTickCount64() - last <= 500;
}
bool bowMotionSeen() { return bowScaledReported.load(std::memory_order_relaxed); }
void setBowScaling(bool active) { bowScalingOn.store(active, std::memory_order_relaxed); }

void setFreeLook(bool active, bool invertX, bool invertY, float sensitivity, int viewMode) {
    const float sens = std::clamp(sensitivity, 0.25f, 2.5f);
    flScaleX.store(invertX ? -sens : sens, std::memory_order_relaxed);
    flScaleY.store(invertY ? -sens : sens, std::memory_order_relaxed);
    if (flActive.load(std::memory_order_acquire) == active) return;
    if (active) {
        if (!freeLookReady()) return;
        // looks not put back yet still hold where the player looks, since the player has not turned since
        flReleasing.store(false, std::memory_order_release);
        gameopts::setPerspectiveOverride(viewMode == 1 ? 2 : 1);
        lastLookAt.store(GetTickCount64(), std::memory_order_release);
        flActive.store(true, std::memory_order_release);
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) logger::info("freelook: on, perspective {}", viewMode == 1 ? 2 : 1);
        return;
    }
    // the third person view stays until each camera looks where the player does again, or 300 ms passed
    flReleaseAt.store(GetTickCount64(), std::memory_order_release);
    flReleasing.store(true, std::memory_order_release);
    flActive.store(false, std::memory_order_release);
}

bool freeLooking() { return flActive.load(std::memory_order_acquire); }

bool freeLookScale(float& x, float& y) {
    if (!flActive.load(std::memory_order_acquire)) return false;
    x = flScaleX.load(std::memory_order_relaxed);
    y = flScaleY.load(std::memory_order_relaxed);
    return std::fabs(x - 1.f) > 0.001f || std::fabs(y - 1.f) > 0.001f;
}

uintptr_t levelRendererPlayer() { return lastLrp.load(std::memory_order_relaxed); }

bool origin(float (&out)[3]) {
    uintptr_t lrp = lastLrp.load(std::memory_order_relaxed);
    int at = offLrpOrigin.load(std::memory_order_relaxed);
    if (!lrp || at < 0) return false;
    return mem::read(lrp + uintptr_t(at), out);
}

} // namespace camera
