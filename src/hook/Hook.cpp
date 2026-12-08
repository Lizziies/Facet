#include "Hook.hpp"
#include "core/Log.hpp"

#include <windows.h>
#include <MinHook.h>

#include <atomic>

namespace hook {

static std::atomic<int> active{0};

Active::Active() { active.fetch_add(1); }
Active::~Active() { active.fetch_sub(1); }

// A thread still runs the last instructions of a detour after it has counted itself out, so the count has to
// stay at zero for a few rounds.
bool drain(unsigned timeoutMs) {
    ULONGLONG end = GetTickCount64() + timeoutMs;
    for (int quiet = 0; quiet < 5; Sleep(10)) {
        if (GetTickCount64() > end) return false;
        quiet = active.load() ? 0 : quiet + 1;
    }
    return true;
}

bool init() {
    auto s = MH_Initialize();
    if (s != MH_OK && s != MH_ERROR_ALREADY_INITIALIZED) {
        logger::error("minhook init failed: {}", MH_StatusToString(s));
        return false;
    }
    return true;
}

// Overlays such as RTSS copy our patched prologue (a jump to a MinHook relay) into their own trampolines. Freeing
// the relays on unload sent those copies into freed memory; parked relays forward to the original instead, at the
// cost of a few kilobytes that stay allocated.
void shutdown() {
    disableAll();
    MH_Park();
}

bool create(const char* name, void* target, void* detour, void** original) {
    if (!target) {
        logger::warn("hook {}: no target", name);
        return false;
    }
    auto s = MH_CreateHook(target, detour, original);
    if (s != MH_OK) {
        logger::error("hook {}: {}", name, MH_StatusToString(s));
        return false;
    }
    logger::info("hook {} at {}", name, target);
    return true;
}

bool install(const char* name, void* target, void* detour, void** original) {
    if (!create(name, target, detour, original)) return false;
    auto s = MH_EnableHook(target);
    if (s == MH_OK) return true;
    logger::error("hook {}: {}", name, MH_StatusToString(s));
    MH_RemoveHook(target);
    return false;
}

void remove(void* target) {
    MH_DisableHook(target);
    MH_RemoveHook(target);
}

bool enableAll() {
    return MH_EnableHook(MH_ALL_HOOKS) == MH_OK;
}

void disableAll() {
    MH_DisableHook(MH_ALL_HOOKS);
}

void* vfunc(void* object, int index) {
    if (!object) return nullptr;
    auto vtable = *static_cast<void***>(object);
    return vtable[index];
}

void* exported(const wchar_t* module, const char* name) {
    HMODULE m = GetModuleHandleW(module);
    if (!m) m = LoadLibraryW(module);
    if (!m) return nullptr;
    return reinterpret_cast<void*>(GetProcAddress(m, name));
}

}
