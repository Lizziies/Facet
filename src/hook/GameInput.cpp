#include "GameInput.hpp"
#include "Hook.hpp"
#include "Input.hpp"
#include "core/Log.hpp"
#include "ui/Ui.hpp"

#include <windows.h>

#include <array>
#include <atomic>
#include <bitset>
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
int hookCount = 0;
thread_local int depth = 0;

struct Nest {
    Nest() { depth++; }
    ~Nest() { depth--; }
};

ULONG release(void* o) { return reinterpret_cast<RefFn>(hook::vfunc(o, 2))(o); }

const Known* knownOf(void* self) {
    void** vt = *static_cast<void***>(self);
    int n = knownCount.load(std::memory_order_acquire);
    for (int i = 0; i < n; i++)
        if (known[i].vtable == vt) return &known[i];
    return nullptr;
}

std::mutex keyLock;
std::bitset<256> stale;
bool keysBlocked = false;

// The menu key belongs to Facet: Right Shift is also a sneak key, and the game reads it here before Facet's
// poll has opened the menu. Matched by scan code as well, in case the reading carries the generic VK_SHIFT.
bool menuKey(const KeyState& k) {
    int vk = input::menuKey();
    if (k.virtualKey == vk) return true;
    UINT scan = MapVirtualKeyW(UINT(vk), MAPVK_VK_TO_VSC_EX);
    return scan && k.scanCode == scan;
}

uint32_t dropMenuKey(KeyState* keys, uint32_t n) {
    uint32_t w = 0;
    for (uint32_t i = 0; i < n; i++)
        if (!menuKey(keys[i])) keys[w++] = keys[i];
    return w;
}

// Keys still held when the menu closes stay hidden until they are let go, or the game would see half a press.
uint32_t filter(KeyState* keys, uint32_t n) {
    std::scoped_lock g(keyLock);
    if (ui::capturing()) {
        keysBlocked = true;
        return 0;
    }
    n = dropMenuKey(keys, n);
    std::bitset<256> present;
    for (uint32_t i = 0; i < n; i++) present.set(keys[i].virtualKey);
    if (keysBlocked) {
        keysBlocked = false;
        stale = present;
    }
    stale &= present;
    if (stale.none()) return n;
    uint32_t w = 0;
    for (uint32_t i = 0; i < n; i++)
        if (!stale[keys[i].virtualKey]) keys[w++] = keys[i];
    return w;
}

uint32_t onKeys(int slot, void* self, uint32_t max, KeyState* out) {
    auto original = reinterpret_cast<KeysFn>(originals[slot]);
    if (depth || !out) return original(self, max, out);
    Nest nest;
    KeyState keys[maxKeys];
    uint32_t n = std::min<uint32_t>(original(self, maxKeys, keys), maxKeys);
    n = std::min(filter(keys, n), max);
    std::memcpy(out, keys, n * sizeof(KeyState));
    return n;
}

uint32_t onCount(int slot, void* self) {
    auto original = reinterpret_cast<CountFn>(originals[slot]);
    if (depth) return original(self);
    const Known* k = knownOf(self);
    if (!k) return original(self);
    Nest nest;
    KeyState keys[maxKeys];
    auto read = reinterpret_cast<KeysFn>(hook::vfunc(self, k->layout->keys));
    uint32_t n = std::min<uint32_t>(read(self, maxKeys, keys), maxKeys);
    return filter(keys, n);
}

std::mutex mouseLock;

// Motion and wheel are absolute counters per device, so the menu's share is cut out of them. Every device needs
// its own pair: a gaming keyboard or a second pointer brings readings with counters of its own, and mixing them
// shows up as a jump of the camera when the menu closes.
struct Track {
    void* device = nullptr;
    bool primed = false, blockedBefore = false;
    int64_t shown[4]{}, raw[4]{};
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

void* deviceOf(void* reading, const Known* k) {
    void* device = nullptr;
    reinterpret_cast<DeviceFn>(hook::vfunc(reading, k->layout->device))(reading, &device);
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
constexpr uint32_t rightButton = 2;

bool onMouse(int slot, void* self, uint8_t* state) {
    auto original = reinterpret_cast<MouseFn>(originals[slot]);
    bool blocked = ui::capturing();
    bool hold = !blocked && !depth && input::holdingUse();
    if (depth || (!blocked && !hold && !adjusting.load(std::memory_order_acquire))) return original(self, state);
    Nest nest;
    bool ok = original(self, state);
    if (!ok || !state) return ok;
    if (hold) *reinterpret_cast<uint32_t*>(state) &= ~rightButton;
    if (!blocked && !adjusting.load(std::memory_order_acquire)) return ok;
    const Known* k = knownOf(self);
    if (!k) return ok;
    void* device = deviceOf(self, k);
    // on the game's own screens the mouse does not turn the camera, so the menu's share can go there unseen
    bool settle = !blocked && offset() && input::gameScreen();
    std::scoped_lock g(mouseLock);
    if (blocked) adjusting = true;
    Track& t = trackOf(device);
    auto* buttons = reinterpret_cast<uint32_t*>(state);
    int64_t* v[4] = {reinterpret_cast<int64_t*>(state + 8), reinterpret_cast<int64_t*>(state + 16),
                     reinterpret_cast<int64_t*>(state + k->layout->wheel), reinterpret_cast<int64_t*>(state + k->layout->wheel + 8)};
    if (!t.primed) {
        t.primed = true;
        for (int i = 0; i < 4; i++) t.shown[i] = t.raw[i] = *v[i];
    }
    for (int i = 0; i < 4; i++) {
        int64_t delta = *v[i] - t.raw[i];
        t.raw[i] = *v[i];
        if (!blocked) t.shown[i] += delta;
        if (settle) t.shown[i] = t.raw[i];
        *v[i] = t.shown[i];
    }
    if (blocked) {
        t.blockedBefore = true;
        *buttons = 0;
        return ok;
    }
    if (t.blockedBefore) {
        t.blockedBefore = false;
        t.staleButtons = *buttons;
    }
    t.staleButtons &= *buttons;
    *buttons &= ~t.staleButtons;
    if (settled()) {
        // fresh tracks next time, primed at the reading the menu opens on, so that moment shows no jump
        for (auto& each : tracks) each = Track{};
        adjusting = false;
    }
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

bool hookOnce(void* target, Role role, const char* api) {
    for (int i = 0; i < hookCount; i++)
        if (targets[i] == target) return true;
    if (!target || hookCount >= maxHooks) return false;
    int slot = hookCount;
    static const char* names[] = {"GetKeyCount", "GetKeyState", "GetMouseState"};
    std::string name = std::string("GameInput ") + api + " " + names[role];
    if (!hook::create(name.c_str(), target, detours[role * maxHooks + slot], &originals[slot])) return false;
    targets[slot] = target;
    hookCount++;
    return true;
}

bool study(void* gi, unsigned kind, const Api& api) {
    void* reading = nullptr;
    auto current = reinterpret_cast<CurrentFn>(hook::vfunc(gi, currentReadingSlot));
    if (FAILED(current(gi, kind, nullptr, &reading)) || !reading) return false;
    void** vt = *static_cast<void***>(reading);
    bool fresh = true;
    int n = knownCount.load();
    for (int i = 0; i < n; i++)
        if (known[i].vtable == vt) fresh = false;
    bool ok = true;
    if (fresh && n < int(known.size())) {
        known[n] = {vt, api.layout};
        knownCount.store(n + 1, std::memory_order_release);
        const Layout& l = *api.layout;
        ok = hookOnce(vt[l.count], RoleCount, api.name) && hookOnce(vt[l.keys], RoleKeys, api.name) &&
             hookOnce(vt[l.mouse], RoleMouse, api.name);
    }
    release(reading);
    return ok;
}

HMODULE runtime() {
    if (HMODULE m = GetModuleHandleW(L"GameInputRedist.dll")) return m;
    return GetModuleHandleW(L"GameInput.dll");
}

bool attach() {
    HMODULE m = runtime();
    if (!m) return false;
    auto init = reinterpret_cast<InitFn>(GetProcAddress(m, "GameInputInitialize"));
    auto create = reinterpret_cast<CreateFn>(GetProcAddress(m, "GameInputCreate"));
    void* root = nullptr;
    if (!init && (!create || FAILED(create(&root)) || !root)) return false;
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
    if (!keyboard || !mouse) return false;
    hook::enableAll();
    logger::info("gameinput: {} hooks, the menu blocks keyboard and mouse", hookCount);
    return true;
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

bool offset() {
    std::scoped_lock g(mouseLock);
    for (auto& t : tracks)
        for (int i = 0; t.primed && i < 4; i++)
            if (t.shown[i] != t.raw[i]) return true;
    return false;
}

}
