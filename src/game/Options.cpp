#include "Options.hpp"
#include "ClientInstance.hpp"
#include "Memory.hpp"
#include "RenderHooks.hpp"
#include "World.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "hook/Hook.hpp"
#include "sig/Scanner.hpp"
#include "sig/Sigs.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

namespace gameopts {

namespace {

using GetFn = void* (*)(uintptr_t options, uintptr_t* out, int id);
using SetBool = void (*)(uintptr_t option, bool value, bool save);
using SetInt = void (*)(uintptr_t option, int value, bool save);
using CanFn = bool (*)(uintptr_t option);
using NotifyFn = void (*)(uintptr_t observer, uintptr_t option);
using GetGammaFn = float (*)(uintptr_t options);
using GetPerspectiveFn = int (*)(uintptr_t options);

GetGammaFn oGetGamma = nullptr;
GetPerspectiveFn oGetPerspective = nullptr;
bool gammaHooked = false;
bool perspectiveHooked = false;
std::atomic<int> perspOverride{-1};
// Snaplook's view, below FreeLook's
std::atomic<int> snapOverride{-1};
std::atomic<int> lastVanillaPersp{0};
std::atomic<int> lastEffectivePersp{0};
std::atomic<bool> dlGammaLogged{false};

struct Option {
    const char* name;
    bool integer;
    int id = -1;
    uintptr_t table = 0;
    int value = -1;
    uintptr_t at = 0;
    std::atomic<int> wanted{-1};
    std::atomic<int> shown{-1};
    int seen = -1, tried = -1, logged = -2;
    bool odd = false;
    bool switchedOn = false;
    // when true, checks vtable in game image instead of exact table equality (for IntOption subclasses)
    bool anyImageTable = false;
    int minVal = 0, maxVal = 1;
};

struct FloatOpt {
    const char* name;
    int id = -1;
    uintptr_t table = 0;
    int value = -1;
    uintptr_t at = 0;
    bool odd = false;
};

uintptr_t base = 0;
uintptr_t imageEnd = 0;
SetBool setBool = nullptr;
SetInt setInt = nullptr;
CanFn canModify = nullptr;
NotifyFn notifyOpt = nullptr;
std::vector<scanner::Region> code;
bool ready = false;
bool gammaReady = false;
bool tpReady = false;
bool animReady = false;
bool tipsAnimReady = false;
int clientSlot = -1, getSlot = -1, observer = -1, override_ = -1;
uintptr_t service = 0;

std::atomic<uintptr_t> client{0};
std::atomic<bool> runningNow{false};
Option vsync{"vsync", true};
Option response{"input response", false};
Option tpOpt{"third person", true};
Option animOpt{"screen animations", false};
Option tipsOpt{"game tips animation", false};
FloatOpt fovOpt{"fov"};
FloatOpt gammaOpt{"gamma"};

std::atomic<float> cachedFov{-1.f};
std::atomic<bool> fbOn{false};
std::atomic<float> fbGamma{10.f};
std::atomic<float> fbFadeMs{0.f};
std::atomic<float> fbBlend{0.f};
std::atomic<ULONGLONG> fbLastMs{0};
std::atomic<bool> dlOn{false};
std::atomic<float> dlBoost{0.f};
bool gammaSaved = false;
float savedGamma = 0.5f;
bool gammaApplied = false;
float lastWrittenGamma = -1.f;

std::atomic<int> animationRequest{-1};
bool animSaved = false;
int savedAnim = 1;
std::atomic<int> animOrigSeen{-1};

std::atomic<int> tipsRequest{-1};
bool tipsSaved = false;
int savedTips = 1;
std::atomic<int> tipsOrigSeen{-1};

int loggedRunning = -1;
unsigned ticks = 0;

bool inGame(uintptr_t fn) {
    for (auto& r : code)
        if (fn >= r.start && fn < r.start + r.size) return true;
    return false;
}

bool inImage(uintptr_t p) { return base && p >= base && p < imageEnd; }

uintptr_t slot(uintptr_t object, int index) {
    uintptr_t table = mem::pointer(object);
    uintptr_t fn = table ? mem::pointer(table + uintptr_t(index) * 8) : 0;
    return inGame(fn) ? fn : 0;
}

void release(uintptr_t counter) {
    if (!counter) return;
    InterlockedDecrement(reinterpret_cast<volatile LONG*>(counter + 8));
}

uintptr_t currentClient() {
    uintptr_t c = client.load(std::memory_order_relaxed);
    if (!c) c = gameclient::get();
    return c;
}

uintptr_t lookupRaw(int id) {
    if (id < 0) return 0;
    uintptr_t c = currentClient();
    uintptr_t getOptions = c ? slot(c, clientSlot) : 0;
    if (!getOptions) return 0;
    uintptr_t options = reinterpret_cast<uintptr_t (*)(uintptr_t)>(getOptions)(c);
    uintptr_t get = options ? slot(options, getSlot) : 0;
    if (!get) return 0;
    uintptr_t out[2]{};
    reinterpret_cast<GetFn>(get)(options, out, id);
    release(out[1]);
    return out[0];
}

uintptr_t find(Option& o) {
    if (o.odd || o.id < 0) return 0;
    uintptr_t p = lookupRaw(o.id);
    if (!p) return 0;
    uintptr_t vt = mem::pointer(p);
    if (o.anyImageTable ? (inImage(vt) && inGame(mem::pointer(vt))) : (vt == o.table)) return p;
    if (!o.odd)
        logger::warn("{}: option {} has another type than expected (table +0x{:X}), left alone", o.name, o.id, vt - base);
    o.odd = true;
    return 0;
}

uintptr_t findFloat(FloatOpt& o) {
    if (o.odd || o.id < 0 || !o.table) return 0;
    uintptr_t p = lookupRaw(o.id);
    if (!p) return 0;
    uintptr_t vt = mem::pointer(p);
    if (vt == o.table) return p;
    logger::warn("{}: float option {} has unexpected table +0x{:X}, left alone", o.name, o.id, vt - base);
    o.odd = true;
    return 0;
}

uintptr_t effective(uintptr_t o) {
    for (int depth = 0; o && depth < 8; depth++) {
        uintptr_t next = mem::pointer(mem::pointer(o + observer) + override_);
        if (!next) return o;
        o = next;
    }
    return o;
}

int read(const Option& o) {
    uintptr_t at = effective(o.at) + uintptr_t(o.value);
    if (o.integer) {
        int32_t v = 0;
        if (!mem::read(at, v) || v < o.minVal || v > o.maxVal) return -1;
        return o.anyImageTable ? int(v) : (v > 0 ? 1 : 0);
    }
    uint8_t v = 0;
    return mem::read(at, v) && v <= 1 ? v : -1;
}

void write(const Option& o, int want) {
    if (o.integer) setInt(o.at, want, false);
    else setBool(o.at, want == 1, false);
}

bool apply(Option& o, bool logChanges = true) {
    o.switchedOn = false;
    if (o.at) {
        uintptr_t vt = mem::pointer(o.at);
        if (o.anyImageTable ? !inImage(vt) : (vt != o.table)) o.at = 0;
    }
    if (!o.at) o.at = find(o);
    if (!o.at) return false;
    int want = o.wanted.load(std::memory_order_relaxed);
    if (want != o.seen) {
        o.seen = want;
        o.tried = -1;
    }
    if (want >= 0 && o.tried != want) {
        o.tried = want;
        if (read(o) != want) {
            if (canModify(o.at)) write(o, want);
            int now = read(o);
            o.switchedOn = now == 1 && want == 1;
            if (logChanges) {
                if (now == want) logger::info("{}: set {} in the running game", o.name, want);
                else logger::warn("{}: the game keeps it {}", o.name, now);
            }
        }
    }
    int now = read(o);
    o.shown.store(now, std::memory_order_relaxed);
    if (logChanges && now != o.logged) {
        o.logged = now;
        logger::info("{}: option {} in the game", o.name, now);
    }
    return true;
}

bool pending(const Option& o) {
    int want = o.wanted.load(std::memory_order_relaxed);
    return want >= 0 && want != o.tried;
}

void tickFloatOptions() {
    // 1. Live FOV value read (used by FOV Changer to preserve dynamic sprint ratio)
    if (fovOpt.id >= 0 && fovOpt.table) {
        if (fovOpt.at && mem::pointer(fovOpt.at) != fovOpt.table) fovOpt.at = 0;
        if (!fovOpt.at) fovOpt.at = findFloat(fovOpt);
        if (fovOpt.at) {
            float v = 0.f;
            if (mem::read(effective(fovOpt.at) + uintptr_t(fovOpt.value), v) && std::isfinite(v) && v >= 30.f && v <= 120.f)
                cachedFov.store(v, std::memory_order_relaxed);
        }
    }

    // 2. Gamma control (prefer Options::getGamma hook; fall back to FloatOption writes only if not hooked)
    if (gammaHooked || !gammaReady) return;
    if (gammaOpt.at && mem::pointer(gammaOpt.at) != gammaOpt.table) gammaOpt.at = 0;
    if (!gammaOpt.at) gammaOpt.at = findFloat(gammaOpt);
    if (!gammaOpt.at) return;

    const bool fb = fbOn.load(std::memory_order_relaxed);
    const bool dl = dlOn.load(std::memory_order_relaxed);
    const bool wantAny = fb || dl;
    float cur = 0.5f;
    if (!mem::read(gammaOpt.at + uintptr_t(gammaOpt.value), cur) || !std::isfinite(cur)) return;

    if (wantAny) {
        if (!gammaSaved) {
            savedGamma = std::clamp(cur, 0.f, 1.f);
            gammaSaved = true;
        }
        float target = fb ? std::clamp(fbGamma.load(std::memory_order_relaxed), 1.f, 15.f)
                          : std::clamp(savedGamma + std::clamp(dlBoost.load(std::memory_order_relaxed), 0.f, 3.5f), 0.f, 4.5f);
        if (!gammaApplied || std::fabs(cur - target) > 0.02f) {
            if (!mem::write(gammaOpt.at + uintptr_t(gammaOpt.value), target)) return;
            uintptr_t obs = mem::pointer(gammaOpt.at + uintptr_t(observer));
            if (obs && notifyOpt) notifyOpt(obs, gammaOpt.at);
#ifdef FACET_SELFTEST
            static bool seenLight = false;
            float actual{};
            if (dl && !fb && !seenLight && mem::read(gammaOpt.at + uintptr_t(gammaOpt.value), actual) &&
                std::fabs(actual - target) < 0.02f && target > savedGamma) {
                seenLight = true;
                logger::info("dynamic lights: gamma boost read back");
            }
#endif
            lastWrittenGamma = target;
            gammaApplied = true;
        }
    } else if (gammaApplied && gammaSaved) {
        mem::write(gammaOpt.at + uintptr_t(gammaOpt.value), savedGamma);
        uintptr_t obs = mem::pointer(gammaOpt.at + uintptr_t(observer));
        if (obs && notifyOpt) notifyOpt(obs, gammaOpt.at);
        gammaApplied = false;
        gammaSaved = false;
        lastWrittenGamma = -1.f;
    }
}

void tick(uintptr_t) {
    const bool urgent = pending(vsync) || pending(response) || pending(tpOpt) || pending(animOpt) || pending(tipsOpt) ||
                        animationRequest.load() != animOpt.wanted.load() || tipsRequest.load() != tipsOpt.wanted.load() ||
                        fbOn.load(std::memory_order_relaxed) || dlOn.load(std::memory_order_relaxed) || gammaApplied;
    if (++ticks % 10 && !urgent) return;

    if (tpReady) {
        int requested = tpOpt.wanted.load(std::memory_order_relaxed);
        if (apply(tpOpt, false) && requested >= 0 && tpOpt.shown.load() == requested) {
            tpOpt.wanted.compare_exchange_strong(requested, -1);
            tpOpt.seen = tpOpt.tried = -1;
        }
    }
    if (animReady) {
        // The game thread owns both the snapshot and the restore. Never change
        // the option before its original value has been read successfully.
        int request = animationRequest.load();
        if (request >= 0 && !animSaved && apply(animOpt, false)) {
            int original = animOpt.shown.load();
            if (original >= 0) {
                savedAnim = original;
                animOrigSeen.store(original, std::memory_order_relaxed);
                animSaved = true;
            }
        }
        if (animSaved) {
            int target = request < 0 ? savedAnim : request;
            animOpt.wanted.store(target);
            bool first = animOpt.seen != target;
            if (apply(animOpt, false) && animOpt.shown.load() == target) {
                if (first && request == 0)
                    logger::info("faster inventory: screen animations confirmed off (original {})", savedAnim);
                if (request < 0) {
                    animSaved = false;
                    animOpt.wanted.store(-1);
                    animOpt.seen = animOpt.tried = -1;
                }
            } else if (first) logger::warn("faster inventory: option change not confirmed");
        } else if (request < 0) {
            apply(animOpt, false);
        }
    }
    if (tipsAnimReady) {
        int request = tipsRequest.load();
        if (request >= 0 && !tipsSaved && apply(tipsOpt, false)) {
            int original = tipsOpt.shown.load();
            if (original >= 0) {
                savedTips = original;
                tipsOrigSeen.store(original, std::memory_order_relaxed);
                tipsSaved = true;
            }
        }
        if (tipsSaved) {
            int target = request < 0 ? savedTips : request;
            tipsOpt.wanted.store(target);
            if (apply(tipsOpt, false) && tipsOpt.shown.load() == target && request < 0) {
                tipsSaved = false;
                tipsOpt.wanted.store(-1);
                tipsOpt.seen = tipsOpt.tried = -1;
            }
        } else if (request < 0) {
            apply(tipsOpt, false);
        }
    }
    tickFloatOptions();

    if (ticks % 20 && !pending(vsync) && !pending(response)) return;
    const bool vsyncLast = vsync.wanted.load(std::memory_order_relaxed) == 0;
    if (!vsyncLast) apply(vsync);
    const bool found = apply(response);
    if (vsyncLast) apply(vsync);
    if (!found) return;
    if (vsync.switchedOn && response.shown.load(std::memory_order_relaxed) == 1 && canModify(response.at)) {
        setBool(response.at, false, false);
        setBool(response.at, true, false);
        logger::info("input response: started again now that vsync is on");
    }
    bool running = mem::pointer(base + service) != 0;
    runningNow.store(running, std::memory_order_relaxed);
    if (int(running) == loggedRunning) return;
    loggedRunning = running;
    logger::info("input response: service {}", running ? "running" : "not running");
}

float getGammaDetour(uintptr_t options) {
    hook::Active hold;
    float vanilla = oGetGamma(options);
    const bool wantFb = fbOn.load(std::memory_order_relaxed);
    const float fade = fbFadeMs.load(std::memory_order_relaxed);
    float blend = fbBlend.load(std::memory_order_relaxed);
    const float goal = wantFb ? 1.f : 0.f;
    if (blend != goal) {
        if (fade <= 1.f) {
            blend = goal;
        } else {
            ULONGLONG now = GetTickCount64();
            ULONGLONG prev = fbLastMs.exchange(now, std::memory_order_relaxed);
            float dt = prev && now >= prev ? std::clamp(float(now - prev), 0.f, 100.f) : 16.f;
            float step = dt / fade;
            blend = goal > blend ? std::min(1.f, blend + step) : std::max(0.f, blend - step);
        }
        fbBlend.store(blend, std::memory_order_relaxed);
    }
    float out = vanilla;
    if (dlOn.load(std::memory_order_relaxed) && blend < 0.99f) {
        float boost = std::clamp(dlBoost.load(std::memory_order_relaxed), 0.f, 12.f);
        if (boost > 0.01f) {
            if (!dlGammaLogged.load(std::memory_order_relaxed) && !dlGammaLogged.exchange(true))
                logger::info("dynamic lights: gamma boost active");
            out = std::clamp(vanilla + boost, 0.f, 14.f);
        }
    }
    if (blend > 0.001f) {
        float target = std::clamp(fbGamma.load(std::memory_order_relaxed), 1.f, 15.f);
        out = out + (target - out) * blend;
        static std::atomic<bool> told{false};
        logger::once(told, "fullbright: the game reads the brighter gamma");
    }
    return out;
}

int getPerspectiveDetour(uintptr_t options) {
    hook::Active hold;
    int vanilla = oGetPerspective(options);
    if (vanilla >= 0 && vanilla <= 2) lastVanillaPersp.store(vanilla, std::memory_order_relaxed);
    int ov = perspOverride.load(std::memory_order_acquire);
    if (ov < 0 || ov > 2) ov = snapOverride.load(std::memory_order_acquire);
    int eff = (ov >= 0 && ov <= 2) ? ov : vanilla;
    static std::atomic<bool> told{false};
    if (eff == ov) logger::once(told, "camera: the game reads facet's perspective {}", eff);
    if (eff >= 0 && eff <= 2 && lastEffectivePersp.exchange(eff, std::memory_order_relaxed) != eff) {
        guard::call("perspective sync", [&] { renderhooks::syncNametagPerspective(eff); });
    }
    return eff;
}

}

void init() {
    auto s = sigs::stats();
    if (s.game.empty()) return;
    if (s.game != s.matched) {
        logger::info("options: no signatures for exactly this version, live option controls stay off");
        return;
    }
    base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    imageEnd = base + reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew)->OptionalHeader.SizeOfImage;

    setBool = reinterpret_cast<SetBool>(sigs::address("BoolOption::set"));
    setInt = reinterpret_cast<SetInt>(sigs::address("IntOption::set"));
    canModify = reinterpret_cast<CanFn>(sigs::address("Option::canModify"));
    notifyOpt = reinterpret_cast<NotifyFn>(sigs::address("Option::notify"));
    clientSlot = sigs::offset("client.getOptions");
    getSlot = sigs::offset("options.getOption");
    vsync.id = sigs::offset("option.vsync");
    vsync.value = sigs::offset("intOption.value");
    response.id = sigs::offset("option.inputResponse");
    response.value = sigs::offset("boolOption.value");
    observer = sigs::offset("option.observer");
    override_ = sigs::offset("observer.override");
    int vsyncTable = sigs::offset("rva.vsyncOption"), bools = sigs::offset("rva.boolOption");
    int floats = sigs::offset("rva.floatOption", -1);
    int floatVal = sigs::offset("floatOption.value", 24);
    int locator = sigs::offset("rva.inputResponseService");
    if (!setBool || !setInt || !canModify || clientSlot < 0 || getSlot < 0 || vsync.id < 0 || vsync.value < 0 ||
        response.id < 0 || response.value < 0 || observer < 0 || override_ < 0 || vsyncTable < 0 || bools < 0 ||
        locator < 0) {
        logger::warn("options: core option offsets not found, live option controls stay off");
        return;
    }
    if (!sigs::address("HudCursorRenderer::render") && !sigs::address("GameRenderer::renderCurrentGame")) {
        logger::warn("options: no render hook to get ClientInstance from");
        return;
    }
    vsync.table = base + uintptr_t(vsyncTable);
    response.table = base + uintptr_t(bools);
    service = uintptr_t(locator);
    code = scanner::codeRegions(base);
    ready = world::hooked();
    if (!ready) return;

    // Optional live options (each gated individually on verified offsets)
    if (int id = sigs::offset("option.thirdPerson", -1); id >= 0) {
        tpOpt.id = id;
        tpOpt.value = vsync.value;
        tpOpt.anyImageTable = true;
        tpOpt.minVal = 0;
        tpOpt.maxVal = 2;
        tpReady = true;
    }
    if (int id = sigs::offset("option.screenAnimations", -1); id >= 0) {
        animOpt.id = id;
        animOpt.value = response.value;
        animOpt.table = base + uintptr_t(bools);
        animReady = true;
    }
    if (int id = sigs::offset("option.gameTipsAnimation", -1); id >= 0) {
        tipsOpt.id = id;
        tipsOpt.value = response.value;
        tipsOpt.table = base + uintptr_t(bools);
        tipsAnimReady = true;
    }
    if (floats >= 0 && floatVal >= 0) {
        fovOpt.id = sigs::offset("option.fov", -1);
        fovOpt.table = base + uintptr_t(floats);
        fovOpt.value = floatVal;
        gammaOpt.id = sigs::offset("option.gamma", -1);
        gammaOpt.table = base + uintptr_t(floats);
        gammaOpt.value = floatVal;
        gammaReady = gammaOpt.id >= 0 && notifyOpt != nullptr;
    }

    // Direct Options::getGamma & Options::getPlayerViewPerspective hooks (instant, zero option-clamp or tick lag)
    if (uintptr_t fnGamma = sigs::address("Options::getGamma")) {
        gammaHooked = hook::create("Options::getGamma", reinterpret_cast<void*>(fnGamma), getGammaDetour, &oGetGamma);
    }
    if (uintptr_t fnPersp = sigs::address("Options::getPlayerViewPerspective")) {
        perspectiveHooked = hook::create("Options::getPlayerViewPerspective", reinterpret_cast<void*>(fnPersp),
                                         getPerspectiveDetour, &oGetPerspective);
    }

    world::onTick(tick, "game options tick");
    logger::info("input response: live switch ready");
    logger::info("options: live switch ready (gammaHook {}, perspHook {}, gammaOpt {}, thirdPerson {}, screenAnim {})",
                 gammaHooked, perspectiveHooked, gammaReady, tpReady, animReady);
}

void shutdown() {
    fbOn.store(false, std::memory_order_relaxed);
    dlOn.store(false, std::memory_order_relaxed);
    perspOverride.store(-1, std::memory_order_release);
    snapOverride.store(-1, std::memory_order_release);
    // Give the player tick time to restore a held perspective before unloading.
    for (int i = 0; i < 25 && tpOpt.wanted.load() >= 0; ++i) Sleep(10);
    if (tpOpt.wanted.exchange(-1) >= 0) logger::warn("freelook: perspective restore not confirmed");
    animationRequest.store(-1);
    tipsRequest.store(-1);
}

void seeClient(uintptr_t c) {
    gameclient::see(c);
    if (ready && client.load(std::memory_order_relaxed) != c) client.store(c, std::memory_order_relaxed);
}

void want(bool gameVsync, bool inputResponse) {
    vsync.wanted.store(gameVsync ? 1 : 0, std::memory_order_relaxed);
    response.wanted.store(inputResponse ? 1 : 0, std::memory_order_relaxed);
}

void leave() {
    vsync.wanted.store(-1, std::memory_order_relaxed);
    response.wanted.store(-1, std::memory_order_relaxed);
}

State inputResponse() {
    return {response.shown.load(std::memory_order_relaxed), vsync.shown.load(std::memory_order_relaxed),
            runningNow.load(std::memory_order_relaxed)};
}

bool available() { return ready; }

float fovValue() { return cachedFov.load(std::memory_order_relaxed); }

bool thirdPersonAvailable() { return perspectiveHooked || (ready && tpReady); }
int thirdPerson() {
    if (perspectiveHooked) return lastVanillaPersp.load(std::memory_order_relaxed);
    return tpOpt.shown.load(std::memory_order_relaxed);
}
int effectivePerspective() {
    int ov = perspOverride.load(std::memory_order_acquire);
    if (ov < 0 || ov > 2) ov = snapOverride.load(std::memory_order_acquire);
    if (ov >= 0 && ov <= 2) return ov;
    if (perspectiveHooked) return lastVanillaPersp.load(std::memory_order_relaxed);
    return tpOpt.shown.load(std::memory_order_relaxed);
}
void wantThirdPerson(int mode) { tpOpt.wanted.store(std::clamp(mode, 0, 2), std::memory_order_relaxed); }
void setPerspectiveOverride(int mode) {
    int v = (mode >= 0 && mode <= 2) ? mode : -1;
    perspOverride.store(v, std::memory_order_release);
    renderhooks::syncNametagPerspective(effectivePerspective());
}
void setSnapPerspective(int mode) {
    int v = (mode >= 0 && mode <= 2) ? mode : -1;
    snapOverride.store(v, std::memory_order_release);
    renderhooks::syncNametagPerspective(effectivePerspective());
}
bool perspectiveOverridable() { return perspectiveHooked; }

bool gammaAvailable() { return gammaHooked || (ready && gammaReady); }
void setFullbright(bool on, float gamma, float fadeMs) {
    fbGamma.store(gamma, std::memory_order_relaxed);
    fbFadeMs.store(std::clamp(fadeMs, 0.f, 1500.f), std::memory_order_relaxed);
    fbLastMs.store(GetTickCount64(), std::memory_order_relaxed);
    if (fadeMs <= 1.f) fbBlend.store(on ? 1.f : 0.f, std::memory_order_relaxed);
    fbOn.store(on, std::memory_order_release);
}
void setDynamicLight(bool on, float boost) {
    dlBoost.store(boost, std::memory_order_relaxed);
    dlOn.store(on, std::memory_order_release);
}

bool screenAnimAvailable() { return ready && animReady; }
void wantScreenAnimations(bool on) { animationRequest.store(on ? 1 : 0); }
void leaveScreenAnimations() { animationRequest.store(-1); }

bool gameTipsAnimAvailable() { return ready && tipsAnimReady; }
void wantGameTipsAnimation(bool on) { tipsRequest.store(on ? 1 : 0); }
void leaveGameTipsAnimation() { tipsRequest.store(-1); }

AnimStatus screenAnimStatus() {
    AnimStatus s;
    s.screenAvail = ready && animReady;
    s.screenOrig = animOrigSeen.load(std::memory_order_relaxed);
    s.screenNow = animOpt.shown.load(std::memory_order_relaxed);
    s.tipsAvail = ready && tipsAnimReady;
    s.tipsOrig = tipsOrigSeen.load(std::memory_order_relaxed);
    s.tipsNow = tipsOpt.shown.load(std::memory_order_relaxed);
    return s;
}

}
