#include "Hook.hpp"
#include "core/Log.hpp"

#include <windows.h>
#include <MinHook.h>

#include <atomic>
#include <mutex>
#include <vector>

namespace hook {

static std::atomic<int> active{0};
static std::mutex recordLock;
static std::vector<Record> made;

static void note(const char* name, void* target, bool in, std::string error = {}) {
    std::scoped_lock g(recordLock);
    for (auto& r : made)
        if (target && r.target == target) {
            r = {name ? std::string(name) : r.name, target, in, std::move(error)};
            return;
        }
    made.push_back({name ? name : "", target, in, std::move(error)});
}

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
        note(name, nullptr, false, "no target");
        return false;
    }
    auto s = MH_CreateHook(target, detour, original);
    if (s != MH_OK) {
        logger::error("hook {}: {}", name, MH_StatusToString(s));
        note(name, target, false, MH_StatusToString(s));
        return false;
    }
    logger::info("hook {} at {}", name, target);
    note(name, target, false);
    return true;
}

bool install(const char* name, void* target, void* detour, void** original) {
    if (!create(name, target, detour, original)) return false;
    auto s = MH_EnableHook(target);
    note(name, target, s == MH_OK, s == MH_OK ? "" : MH_StatusToString(s));
    if (s == MH_OK) return true;
    logger::error("hook {}: {}", name, MH_StatusToString(s));
    MH_RemoveHook(target);
    return false;
}

// MinHook takes a snapshot of every thread on the system and suspends the game's for each enable, about 20 ms of
// the calling thread per hook; queued, that happens once for all of them.
int installAll(std::initializer_list<Spec> specs) { return installAll(std::vector<Spec>(specs)); }

int installAll(const std::vector<Spec>& specs) {
    std::vector<void*> queued;
    for (auto& s : specs) {
        if (!create(s.name, s.target, s.detour, s.original)) continue;
        if (MH_QueueEnableHook(s.target) == MH_OK) {
            queued.push_back(s.target);
            continue;
        }
        note(s.name, s.target, false, "not queued");
        MH_RemoveHook(s.target);
    }
    if (queued.empty()) return 0;
    if (MH_ApplyQueued() == MH_OK) {
        for (void* target : queued) note(nullptr, target, true);
        return int(queued.size());
    }
    // one by one, so that only a hook that can't be enabled stays out
    int in = 0;
    for (void* target : queued) {
        auto s = MH_EnableHook(target);
        const bool ok = s == MH_OK || s == MH_ERROR_ENABLED;
        note(nullptr, target, ok, ok ? "" : MH_StatusToString(s));
        if (ok) {
            in++;
            continue;
        }
        logger::error("hook at {}: {}", target, MH_StatusToString(s));
        MH_RemoveHook(target);
    }
    return in;
}

void remove(void* target) {
    MH_DisableHook(target);
    MH_RemoveHook(target);
    note(nullptr, target, false, "removed");
}

bool enableAll() {
    if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) return false;
    std::scoped_lock g(recordLock);
    for (auto& r : made)
        if (r.target && r.error.empty()) r.in = true;
    return true;
}

std::vector<Record> records() {
    std::scoped_lock g(recordLock);
    return made;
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
