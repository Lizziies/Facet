#include "Allocator.hpp"
#include "Memory.hpp"
#include "core/Log.hpp"

#include <windows.h>

#include <cstring>
#include <string_view>

namespace alloc {

namespace {

// The game allocates through MallocRedirect.dll, which is mimalloc 2.1. Its purge delay defaults to 10 ms: memory
// freed during a UI rebuild is decommitted almost at once and faulted back in by the next one. 0.3.6-test4 counted
// 80,000 to 130,000 page faults a minute on a server and up to 95,000 inside a single 212 ms hitch.
// Every decommit also costs a TLB flush on all of the game's threads.
constexpr long purgeDelayMs = 60000;

// mi_option_desc_t: the value is a long, then the init state (2 = read), the option id and the name
struct Option {
    long value;
    int init;
    int id;
    int pad;
    const char* name;
    const char* legacyName;
};
static_assert(sizeof(Option) == 32);

Option* purgeDelay = nullptr;
long original = 0;

template <class Fn>
void eachSection(HMODULE mod, Fn fn) {
    auto base = reinterpret_cast<uintptr_t>(mod);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    auto* s = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s)
        fn(base + s->VirtualAddress, size_t(s->Misc.VirtualSize), s->Characteristics);
}

const char* findName(HMODULE mod, std::string_view name) {
    const char* found = nullptr;
    eachSection(mod, [&](uintptr_t start, size_t size, DWORD flags) {
        if (found || (flags & IMAGE_SCN_MEM_EXECUTE) || !(flags & IMAGE_SCN_MEM_READ)) return;
        std::string_view all(reinterpret_cast<const char*>(start), size);
        for (size_t at = all.find(name); at != std::string_view::npos; at = all.find(name, at + 1)) {
            if (at && all[at - 1]) continue;
            if (at + name.size() < all.size() && !all[at + name.size()]) {
                found = all.data() + at;
                return;
            }
        }
    });
    return found;
}

Option* findOption(HMODULE mod, const char* name) {
    Option* found = nullptr;
    eachSection(mod, [&](uintptr_t start, size_t size, DWORD flags) {
        if (found || !(flags & IMAGE_SCN_MEM_WRITE)) return;
        for (uintptr_t at = (start + 7) & ~uintptr_t(7); at + sizeof(Option) <= start + size; at += 8) {
            auto* o = reinterpret_cast<Option*>(at);
            if (o->name != name || o->init < 0 || o->init > 2 || o->value < -1 || o->value > 3600000) continue;
            found = o;
            return;
        }
    });
    return found;
}

}

void tune() {
    HMODULE mod = GetModuleHandleW(L"MallocRedirect.dll");
    if (!mod) {
        logger::info("allocator: no MallocRedirect.dll in the game, left as it is");
        return;
    }
    const char* name = findName(mod, "purge_delay");
    Option* o = name ? findOption(mod, name) : nullptr;
    if (!o) {
        logger::warn("allocator: mimalloc's purge_delay option not found, left as it is");
        return;
    }
    original = o->value;
    if (!mem::write<long>(reinterpret_cast<uintptr_t>(&o->value), purgeDelayMs) ||
        !mem::write<int>(reinterpret_cast<uintptr_t>(&o->init), 2)) {
        logger::warn("allocator: purge_delay not writable, left as it is");
        return;
    }
    purgeDelay = o;
    logger::info("allocator: mimalloc purge delay {} ms, now {} ms", original, purgeDelayMs);
}

void restore() {
    if (!purgeDelay) return;
    mem::write<long>(reinterpret_cast<uintptr_t>(&purgeDelay->value), original);
    purgeDelay = nullptr;
}

}
