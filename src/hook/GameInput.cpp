#include "GameInput.hpp"
#include "Movement.hpp"
#include "Frames.hpp"
#include "Hook.hpp"
#include "Input.hpp"
#include "core/Client.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "game/Camera.hpp"
#include "modules/FovMotion.hpp"
#include "ui/Ui.hpp"

#include <windows.h>

#include <array>
#include <atomic>
#include <bitset>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>

namespace gameinput {

namespace {

// Slots and layouts come from the public GameInput.h of every API version (v0 to v3). IGameInput keeps
// GetCurrentReading at slot 4 in all of them. IGameInputReading lost two methods after v0, so its key and mouse
// getters sit two slots lower from v1 on, and v1 added fields to GameInputMouseState that move the wheel back.
constexpr int currentReadingSlot = 4;
constexpr unsigned kindKeyboard = 0x10;
constexpr unsigned kindMouse = 0x20;
constexpr int maxKeys = 64;
constexpr int maxHooks = 12;

struct KeyState {
    uint32_t scanCode;
    uint32_t codePoint;
    uint8_t virtualKey;
    bool isDeadKey;
};

struct Layout {
    int count, keys, mouse, device, wheel;
};

constexpr Layout layoutV0{14, 15, 16, 6, 24};
constexpr Layout layoutV1{12, 13, 14, 5, 40};

struct Api {
    const char* name;
    GUID iid;
    const Layout* layout;
};

const Api apis[] = {
    {"v3", {0x20EFC1C7, 0x5D9A, 0x43BA, {0xB2, 0x6F, 0xB8, 0x07, 0xFA, 0x48, 0x60, 0x9C}}, &layoutV1},
    {"v2", {0xBBAA66D2, 0x837A, 0x40F7, {0xA3, 0x03, 0x91, 0x7D, 0x50, 0x09, 0x55, 0xF4}}, &layoutV1},
    {"v1", {0x40FFB7E4, 0x6150, 0x407A, {0xB4, 0x39, 0x13, 0x2B, 0xAD, 0xC0, 0x8D, 0x2D}}, &layoutV1},
    {"v0", {0x11BE2A7E, 0x4254, 0x445A, {0x9C, 0x09, 0xFF, 0xC4, 0x0F, 0x00, 0x69, 0x18}}, &layoutV0},
};

using InitFn = HRESULT(WINAPI*)(REFIID, void**);
using CreateFn = HRESULT(WINAPI*)(void**);
using QueryFn = HRESULT(STDMETHODCALLTYPE*)(void*, REFIID, void**);
using RefFn = ULONG(STDMETHODCALLTYPE*)(void*);
using CurrentFn = HRESULT(STDMETHODCALLTYPE*)(void*, unsigned, void*, void**);
using CountFn = uint32_t(STDMETHODCALLTYPE*)(void*);
using KeysFn = uint32_t(STDMETHODCALLTYPE*)(void*, uint32_t, KeyState*);
using MouseFn = bool(STDMETHODCALLTYPE*)(void*, uint8_t*);
using DeviceFn = void(STDMETHODCALLTYPE*)(void*, void**);

struct Known {
    void** vtable = nullptr;
    const Layout* layout = nullptr;
};

enum class Phase { Searching, Hooked, Absent };

std::atomic<Phase> phase{Phase::Searching};
std::array<Known, 16> known{};
std::atomic<int> knownCount{0};
std::array<void*, maxHooks> originals{};
std::array<void*, maxHooks> targets{};
// Layout of the reading object behind each hooked slot. Stored at install time so a reading instance whose
// vtable address differs from the one studied at attach still scales and filters instead of aborting.
std::array<const Layout*, maxHooks> slotLayout{};
int hookCount = 0;
std::atomic<ULONGLONG> lastKeyReadAt{0};
thread_local int depth = 0;

struct Nest {
    Nest() { depth++; }
    ~Nest() { depth--; }
};

ULONG release(void* o) { return reinterpret_cast<RefFn>(hook::vfunc(o, 2))(o); }

std::mutex keyLock;
std::bitset<256> stale;
bool keysBlocked = false;
std::atomic<bool> keyFilterActive{false};
std::atomic<int> cachedMenuVk{0};
std::atomic<UINT> cachedMenuScan{0};

// The menu key belongs to Facet: Right Shift is also a sneak key, and the game reads it here before Facet's
// poll has opened the menu. Matched by scan code as well, in case the reading carries the generic VK_SHIFT.
bool menuKey(const KeyState& k) {
    int vk = input::menuKey();
    if (k.virtualKey == vk) return true;
    UINT scan = cachedMenuScan.load(std::memory_order_relaxed);
    if (cachedMenuVk.load(std::memory_order_relaxed) != vk) {
        scan = MapVirtualKeyW(UINT(vk), MAPVK_VK_TO_VSC_EX);
        cachedMenuScan.store(scan, std::memory_order_relaxed);
        cachedMenuVk.store(vk, std::memory_order_relaxed);
    }
    return scan && k.scanCode == scan;
}

uint32_t dropMenuKey(KeyState* keys, uint32_t n) {
    // leave the menu key alone on game screens / chat and while typing in an overlay text field
    bool eatMenuKey = ui::menuOpen() ? !ui::typing() : input::gameMouse();
    if (!eatMenuKey) return n;
    uint32_t w = 0;
    for (uint32_t i = 0; i < n; i++)
        if (!menuKey(keys[i])) keys[w++] = keys[i];
    return w;
}

// Keys still held when the menu closes stay hidden until they are let go, or the game would see half a press.
// Also updates live key bitset for Keystrokes and applies Null Movement (SOCD) and Inventory Lock key filtering.
uint8_t keyVk(const KeyState& k) {
    if (k.virtualKey) return k.virtualKey;
    UINT vk = k.scanCode ? MapVirtualKeyW(k.scanCode, MAPVK_VSC_TO_VK) : 0;
    return vk < 256 ? uint8_t(vk) : 0;
}

uint32_t filter(KeyState* keys, uint32_t n) {
    std::scoped_lock g(keyLock);
    // Track live pressed keys for zero-overhead Keystrokes HUD
    static std::bitset<256> prevLive;
    std::bitset<256> rawNow;
    for (uint32_t i = 0; i < n; i++) rawNow.set(keyVk(keys[i]));
    std::bitset<256> diff = rawNow ^ prevLive;
    if (diff.any()) {
        for (int vk = 0; vk < 256; vk++)
            if (diff.test(size_t(vk))) input::setLiveKey(vk, rawNow.test(size_t(vk)));
        prevLive = rawNow;
    }

    if (ui::capturing()) {
        keysBlocked = true;
        keyFilterActive.store(true, std::memory_order_release);
        return 0;
    }
    n = dropMenuKey(keys, n);

    // Null Movement (SOCD): update priority on real key transitions and keep single-key state aligned.
    static movement::Axis horizontal, vertical;
    if (input::nullMovementOn() && input::gameMouse() && !input::nullMovementPausedNow()) {

        const bool neutral = input::nullMovementMode() == 1;
        const bool aDown = rawNow.test('A'), dDown = rawNow.test('D');
        const bool wDown = rawNow.test('W'), sDown = rawNow.test('S');
        const bool adBoth = input::nullMovementAd() && aDown && dDown;
        const bool wsBoth = input::nullMovementWs() && wDown && sDown;
        int stripX = neutral ? 0 : horizontal.suppress(aDown, dDown, 'A', 'D', input::latestMovementKey(true));
        int stripY = neutral ? 0 : vertical.suppress(wDown, sDown, 'W', 'S', input::latestMovementKey(false));
        if (!input::nullMovementAd()) stripX = 0;
        if (!input::nullMovementWs()) stripY = 0;
        if (neutral) horizontal = vertical = {};
        if (stripX || stripY || (neutral && (adBoth || wsBoth))) {
            const auto before = n;
            uint32_t w = 0;
            for (uint32_t i = 0; i < n; i++) {
                uint8_t vk = keyVk(keys[i]);
                if (neutral && adBoth && (vk == 'A' || vk == 'D')) continue;
                if (neutral && wsBoth && (vk == 'W' || vk == 'S')) continue;
                if ((stripX && vk == stripX) || (stripY && vk == stripY)) continue;
                keys[w++] = keys[i];
            }
            n = w;
            if (n < before) {
                if (adBoth) input::reportMovement(true);
                if (wsBoth) input::reportMovement(false);
            }
        }
    } else {
        horizontal = vertical = {};
    }

    // Inventory Lock (Drop Lock Q + Container Hotbar 1-9 Lock)
    if (input::hasKeyFilters()) {
        uint32_t w = 0;
        for (uint32_t i = 0; i < n; i++)
            if (!input::shouldBlockKey(keyVk(keys[i]))) keys[w++] = keys[i];
        n = w;
    }

    std::bitset<256> present;
    for (uint32_t i = 0; i < n; i++) present.set(keyVk(keys[i]));
    static bool toldFreeLookWalk = false;
    if (!toldFreeLookWalk && camera::freeLooking() && (present.test('W') || present.test('A') || present.test('S') || present.test('D'))) {
        toldFreeLookWalk = true;
        logger::info("freelook: movement keys reach the game while looking around");
    }
    if (keysBlocked) {
        keysBlocked = false;
        stale = present;
    }
    stale &= present;
    if (stale.none()) {
        keyFilterActive.store(input::hasKeyFilters(), std::memory_order_release);
        return n;
    }
    uint32_t w = 0;
    for (uint32_t i = 0; i < n; i++)
        if (!stale[keyVk(keys[i])]) keys[w++] = keys[i];
    return w;
}

uint32_t onKeys(int slot, void* self, uint32_t max, KeyState* out) {
    auto original = reinterpret_cast<KeysFn>(originals[slot]);
    if (depth || !out || !self) return original(self, max, out);
    lastKeyReadAt.store(GetTickCount64(), std::memory_order_relaxed);
    Nest nest;
    uint32_t result = 0;
    bool ok = guard::call("gameinput keys", [&] {
        KeyState keys[maxKeys];
        uint32_t n = std::min<uint32_t>(original(self, maxKeys, keys), maxKeys);
        n = std::min(filter(keys, n), max);
        std::memcpy(out, keys, n * sizeof(KeyState));
        result = n;
    });
    return ok ? result : 0;
}

uint32_t onCount(int slot, void* self) {
    auto original = reinterpret_cast<CountFn>(originals[slot]);
    if (depth || !self) return original(self);
    lastKeyReadAt.store(GetTickCount64(), std::memory_order_relaxed);
    if (!ui::capturing() && !keyFilterActive.load(std::memory_order_acquire) && !input::hasKeyFilters()) {
        uint32_t rawCount = original(self);
        if (rawCount == 0) {
            // Ensure live keys clear cleanly when all keys are released
            KeyState empty[1]{};
            filter(empty, 0);
            return 0;
        }
    }
    Nest nest;
    uint32_t result = 0;
    bool ok = guard::call("gameinput count", [&] {
        const Layout* layout = slotLayout[slot];
        if (!layout) {
            result = original(self);
            return;
        }
        KeyState keys[maxKeys];
        auto read = reinterpret_cast<KeysFn>(hook::vfunc(self, layout->keys));
        uint32_t n = std::min<uint32_t>(read(self, maxKeys, keys), maxKeys);
        result = filter(keys, n);
    });
    return ok ? result : 0;
}

std::mutex mouseLock;

// Motion and wheel are absolute counters per device, so the menu's share is cut out of them. Every device needs
// its own pair: a gaming keyboard or a second pointer brings readings with counters of its own, and mixing them
// shows up as a jump of the camera when the menu closes.
struct Track {
    void* device = nullptr;
    bool primed = false, blockedBefore = false;
    int64_t shown[4]{}, raw[4]{};
    double remX = 0.0, remY = 0.0;
    uint32_t staleButtons = 0;
};

std::array<Track, 8> tracks{};
size_t nextTrack = 0;
// true from the moment the menu takes the mouse until every device lines up with the game again; otherwise readings
// go to the game untouched, without a single extra call in the way
std::atomic<bool> adjusting{false};

bool settled() {
    for (auto& t : tracks) {
        if (!t.primed) continue;
        if (t.blockedBefore || t.staleButtons) return false;
        for (int i = 0; i < 4; i++)
            if (t.shown[i] != t.raw[i]) return false;
    }
    return true;
}

void* deviceOf(void* reading, const Layout* layout) {
    void* device = nullptr;
    reinterpret_cast<DeviceFn>(hook::vfunc(reading, layout->device))(reading, &device);
    // only the address is kept, as a key; GameInput holds the device for as long as it is connected
    if (device) release(device);
    return device;
}

Track& trackOf(void* device) {
    for (auto& t : tracks)
        if (t.primed && t.device == device) return t;
    Track& t = tracks[nextTrack++ % tracks.size()];
    t = Track{};
    t.device = device;
    return t;
}

// GameInputMouseButtons: left 1, right 2, middle 4
constexpr uint32_t leftButton = 1;
constexpr uint32_t rightButton = 2;

bool hasOffsetLocked() {
    for (auto& t : tracks)
        for (int i = 0; t.primed && i < 4; i++)
            if (t.shown[i] != t.raw[i]) return true;
    return false;
}

bool stamped(bool ok) {
    if (ok) frames::mouseRead();
    return ok;
}

bool onMouse(int slot, void* self, uint8_t* state) {
    auto original = reinterpret_cast<MouseFn>(originals[slot]);
    if (depth || !self) return original(self, state);
    bool blocked = ui::capturing();
    bool hold = !blocked && input::holdingUse();
    bool lock = !blocked && input::guardingClicks();
    bool playing = !blocked && input::gameMouse();
    float flX = 1.f, flY = 1.f;
    bool fl = playing && camera::freeLookScale(flX, flY);
    bool zw = playing && input::zoomWheelActive();
    float mScale = playing ? (camera::turnDeltaObserved() ? (camera::bowUsesTurn() ? 1.f : input::bowScale()) : input::mouseScale()) : 1.f;
    bool scaleActive = std::fabs(mScale - 1.f) > 0.001f;
    bool observe = !blocked && fov::tracking.load(std::memory_order_relaxed) && client::facetFeel();
    Nest nest;
    bool ok = stamped(original(self, state));
    if (!ok || !state) return ok;
    // Update live mouse buttons for Keystrokes & Block Hit (3 atomic stores, zero locks)
    {
        uint32_t bmask = *reinterpret_cast<const uint32_t*>(state);
        input::setLiveMouse(0, (bmask & leftButton) != 0);
        input::setLiveMouse(1, (bmask & rightButton) != 0);
        input::setLiveMouse(2, (bmask & 4u) != 0);
    }
    if (!observe && !blocked && !hold && !lock && !fl && !zw && !scaleActive && !adjusting.load(std::memory_order_acquire)) return ok;
    guard::call("gameinput mouse", [&] {
        // Smooth FOV only reads the motion counters; the reading itself stays as it is
        if (observe) {
            uint32_t x = 0, y = 0;
            std::memcpy(&x, state + 8, 4);
            std::memcpy(&y, state + 16, 4);
            fov::position.store((uint64_t(y) << 32) | x, std::memory_order_relaxed);
        }
        auto& buttons = *reinterpret_cast<uint32_t*>(state);
        if (hold) buttons &= ~rightButton;
        for (int b = 0; lock && b < 2; b++) {
            uint32_t bit = b ? rightButton : leftButton;
            if (!(buttons & bit)) input::releaseClick(b);
            else if (input::swallowClick(b)) buttons &= ~bit;
        }
        if (!blocked && !fl && !zw && !scaleActive && !adjusting.load(std::memory_order_acquire)) return;
        const Layout* layout = slotLayout[slot];
        if (!layout) return;
        void* device = deviceOf(self, layout);
        // read caller memory before taking mouseLock so a fault never skips unlocking
        uint32_t curButtons = *reinterpret_cast<uint32_t*>(state);
        int64_t curV[4] = {
            *reinterpret_cast<int64_t*>(state + 8),
            *reinterpret_cast<int64_t*>(state + 16),
            *reinterpret_cast<int64_t*>(state + layout->wheel),
            *reinterpret_cast<int64_t*>(state + layout->wheel + 8),
        };
        // on the game's own screens the mouse does not turn the camera, so the menu's share can go there unseen
        bool screenReady = !blocked && !fl && !zw && !scaleActive && input::gameScreen();
        uint32_t outButtons = curButtons;
        int64_t outV[4]{};
        float zwNotch = 0.f;
        {
            std::scoped_lock g(mouseLock);
            if (blocked || fl || zw || scaleActive) adjusting = true;
            bool settle = screenReady && hasOffsetLocked();
            if (settle) {
                for (auto& each : tracks) each = Track{};
                adjusting = false;
                for (int i = 0; i < 4; i++) outV[i] = curV[i];
                outButtons = curButtons;
            } else {
                Track& t = trackOf(device);
                if (!t.primed) {
                    t.primed = true;
                    for (int i = 0; i < 4; i++) t.shown[i] = t.raw[i] = curV[i];
                }
                int64_t d[4]{};
                for (int i = 0; i < 4; i++) {
                    d[i] = curV[i] - t.raw[i];
                    t.raw[i] = curV[i];
                }
                if (!blocked) {
                    if (fl) {
                        // FreeLook's own sensitivity and inverted axes; the game still turns the camera
                        double sx = double(d[0]) * double(flX) + t.remX;
                        double sy = double(d[1]) * double(flY) + t.remY;
                        int64_t ix = int64_t(std::trunc(sx)), iy = int64_t(std::trunc(sy));
                        t.remX = sx - double(ix);
                        t.remY = sy - double(iy);
                        t.shown[0] += ix;
                        t.shown[1] += iy;
                    } else if (scaleActive) {
                        if (d[0] || d[1]) {
                            camera::noteDeviceScale();
                            camera::reportBowMotion("GameInput");
                        }
                        double sx = double(d[0]) * double(mScale) + t.remX;
                        double sy = double(d[1]) * double(mScale) + t.remY;
                        int64_t ix = int64_t(std::trunc(sx)), iy = int64_t(std::trunc(sy));
                        t.remX = sx - double(ix);
                        t.remY = sy - double(iy);
                        t.shown[0] += ix;
                        t.shown[1] += iy;
                    } else {
                        t.remX = t.remY = 0.0;
                        t.shown[0] += d[0];
                        t.shown[1] += d[1];
                    }
                    if (zw) {
                        zwNotch = float(d[3]) / 120.f;
                    } else {
                        t.shown[3] += d[3];
                    }
                    t.shown[2] += d[2];
                }
                for (int i = 0; i < 4; i++) outV[i] = t.shown[i];
                if (blocked) {
                    t.blockedBefore = true;
                    outButtons = 0;
                } else {
                    if (t.blockedBefore) {
                        t.blockedBefore = false;
                        t.staleButtons = curButtons;
                    }
                    t.staleButtons &= curButtons;
                    outButtons = curButtons & ~t.staleButtons;
                    if (!fl && !zw && !scaleActive && settled()) {
                        // fresh tracks next time, primed at the reading the menu opens on, so that moment shows no jump
                        for (auto& each : tracks) each = Track{};
                        adjusting = false;
                    }
                }
            }
        }
        if (zwNotch != 0.f) input::fireZoomWheel(zwNotch);
        *reinterpret_cast<uint32_t*>(state) = outButtons;
        *reinterpret_cast<int64_t*>(state + 8) = outV[0];
        *reinterpret_cast<int64_t*>(state + 16) = outV[1];
        *reinterpret_cast<int64_t*>(state + layout->wheel) = outV[2];
        *reinterpret_cast<int64_t*>(state + layout->wheel + 8) = outV[3];
    });
    return ok;
}

template <int N>
uint32_t STDMETHODCALLTYPE countDetour(void* self) {
    hook::Active active;
    return onCount(N, self);
}

template <int N>
uint32_t STDMETHODCALLTYPE keysDetour(void* self, uint32_t max, KeyState* out) {
    hook::Active active;
    return onKeys(N, self, max, out);
}

template <int N>
bool STDMETHODCALLTYPE mouseDetour(void* self, uint8_t* state) {
    hook::Active active;
    return onMouse(N, self, state);
}

enum Role { RoleCount, RoleKeys, RoleMouse };

template <int... N>
std::array<void*, 3 * maxHooks> detourTable(std::integer_sequence<int, N...>) {
    return {reinterpret_cast<void*>(&countDetour<N>)..., reinterpret_cast<void*>(&keysDetour<N>)...,
            reinterpret_cast<void*>(&mouseDetour<N>)...};
}

const auto detours = detourTable(std::make_integer_sequence<int, maxHooks>{});

std::array<std::string, maxHooks> hookNames;
std::vector<hook::Spec> pending;

// queued and enabled together in attach(): one by one, each enable froze the game's threads for about 30 ms
bool hookOnce(void* target, Role role, const char* api, const Layout* layout) {
    for (int i = 0; i < hookCount; i++)
        if (targets[i] == target) return true;
    if (!target || hookCount >= maxHooks) return false;
    int slot = hookCount;
    static const char* names[] = {"GetKeyCount", "GetKeyState", "GetMouseState"};
    hookNames[slot] = std::string("GameInput ") + api + " " + names[role];
    pending.push_back({hookNames[slot].c_str(), target, detours[role * maxHooks + slot], &originals[slot]});
    targets[slot] = target;
    slotLayout[slot] = layout;
    hookCount++;
    return true;
}

bool study(void* gi, unsigned kind, const Api& api) {
    bool ok = false;
    guard::call("gameinput study", [&] {
        void* reading = nullptr;
        auto current = reinterpret_cast<CurrentFn>(hook::vfunc(gi, currentReadingSlot));
        if (FAILED(current(gi, kind, nullptr, &reading)) || !reading) return;
        void** vt = *static_cast<void***>(reading);
        bool fresh = true;
        int n = knownCount.load();
        for (int i = 0; i < n; i++)
            if (known[i].vtable == vt) fresh = false;
        ok = true;
        if (fresh && n < int(known.size())) {
            const Layout& l = *api.layout;
            known[n] = {vt, api.layout};
            knownCount.store(n + 1, std::memory_order_release);
            bool a = hookOnce(vt[l.count], RoleCount, api.name, api.layout);
            bool b = hookOnce(vt[l.keys], RoleKeys, api.name, api.layout);
            bool c = hookOnce(vt[l.mouse], RoleMouse, api.name, api.layout);
            ok = a && b && c;
        }
        release(reading);
    });
    return ok;
}

HMODULE runtime() {
    if (HMODULE m = GetModuleHandleW(L"GameInputRedist.dll")) return m;
    return GetModuleHandleW(L"GameInput.dll");
}

bool attach() {
    if (client::unloading()) return false;
    HMODULE m = runtime();
    if (!m) return false;
    bool attached = false;
    guard::call("gameinput attach", [&] {
        auto init = reinterpret_cast<InitFn>(GetProcAddress(m, "GameInputInitialize"));
        auto create = reinterpret_cast<CreateFn>(GetProcAddress(m, "GameInputCreate"));
        void* root = nullptr;
        if (!init && (!create || FAILED(create(&root)) || !root)) return;
        bool keyboard = false, mouse = false;
        for (auto& api : apis) {
            void* gi = nullptr;
            if (init) init(api.iid, &gi);
            else reinterpret_cast<QueryFn>(hook::vfunc(root, 0))(root, api.iid, &gi);
            if (!gi) continue;
            keyboard |= study(gi, kindKeyboard, api);
            mouse |= study(gi, kindMouse, api);
            release(gi);
        }
        if (root) release(root);
        const size_t queued = pending.size();
        const int in = queued ? hook::installAll(pending) : 0;
        pending.clear();
        if (in < int(queued)) logger::warn("gameinput: only {} of {} hooks could be enabled", in, queued);
        if (!keyboard || !mouse) return;
        logger::info("gameinput: {} hooks, the menu blocks keyboard and mouse", hookCount);
        attached = true;
    });
    return attached;
}

}

void tick() {
    if (phase != Phase::Searching) return;
    static ULONGLONG next = 0;
    static int tries = 0;
    ULONGLONG now = GetTickCount64();
    if (now < next) return;
    next = now + 2000;
    if (attach()) {
        phase = Phase::Hooked;
        return;
    }
    if (!runtime() && ++tries >= 5) {
        phase = Phase::Absent;
        logger::info("gameinput: not loaded, input comes through window messages");
    }
}

bool active() { return phase == Phase::Hooked; }

bool keyPathActive() {
    ULONGLONG at = lastKeyReadAt.load(std::memory_order_relaxed);
    return at && GetTickCount64() - at <= 2000;
}

bool offset() {
    std::scoped_lock g(mouseLock);
    return hasOffsetLocked();
}

}
