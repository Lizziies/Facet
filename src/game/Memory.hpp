#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>

#ifndef _MSC_VER
namespace guard {
unsigned long attempt(void (*fn)(void*), void* ctx);
bool trapping();
}
#endif

namespace mem {

inline std::atomic<uint32_t> frameStamp{1};

inline void nextFrame() { frameStamp.fetch_add(1, std::memory_order_relaxed); }

inline bool readable(uintptr_t address, size_t size) {
    return size > 0 && address >= 0x10000 && address < 0x7FFFFFFF0000 && size <= 0x7FFFFFFF0000 - address;
}

// Most writes go to the game's own heap objects, which are writable anyway. Asking once per page and frame is
// one syscall instead of VirtualProtect calls, and checks every 4 KB page touched by [address, address + size).
inline bool writable(uintptr_t address, size_t size) {
    if (!readable(address, size)) return false;
    struct Entry {
        uintptr_t page;
        uint32_t stamp;
        bool ok;
    };
    thread_local Entry cache[8]{};
    uintptr_t first = address & ~uintptr_t(0xFFF);
    uintptr_t last = (address + size - 1) & ~uintptr_t(0xFFF);
    uint32_t now = frameStamp.load(std::memory_order_relaxed);
    for (uintptr_t page = first;; page += 0x1000) {
        Entry& e = cache[(page >> 12) & 7];
        bool ok = false;
        if (e.page == page && e.stamp == now) {
            ok = e.ok;
        } else {
            MEMORY_BASIC_INFORMATION mbi{};
            // a dll's data section stays copy-on-write until its page is first written
            ok = VirtualQuery(reinterpret_cast<void*>(page), &mbi, sizeof(mbi)) && mbi.State == MEM_COMMIT &&
                 (mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE | PAGE_WRITECOPY)) &&
                 !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS));
            e = {page, now, ok};
        }
        if (!ok) return false;
        if (page == last) break;
    }
    return true;
}

// set while a guarded read runs, so the fault net does not report an address that was only being tried
inline thread_local int probing = 0;

inline bool readSlow(uintptr_t address, void* out, size_t size) {
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), out, size, &got) && got == size;
}

// The live readers take a thousand and more values a frame. ReadProcessMemory is a system call each time (measured
// 332 ns); a copy under a fault handler is the same protection against a pointer that has gone away for 2.6 ns.
inline bool readFast(uintptr_t address, void* out, size_t size) {
#ifdef _MSC_VER
    bool ok = true;
    probing++;
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(address), size);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    probing--;
    return ok;
#else
    if (!guard::trapping()) return readSlow(address, out, size);
    struct Copy {
        void* to;
        const void* from;
        size_t size;
    } c{out, reinterpret_cast<const void*>(address), size};
    probing++;
    bool ok = !guard::attempt([](void* p) {
        auto* c = static_cast<Copy*>(p);
        std::memcpy(c->to, c->from, c->size);
    }, &c);
    probing--;
    return ok;
#endif
}

template <class T>
bool read(uintptr_t address, T& out) {
    if (!readable(address, sizeof(T))) return false;
    return readFast(address, &out, sizeof(T));
}

// big blocks (the heap sweep) stay with the system call, which copies what it can without a fault per page
inline bool readBytes(uintptr_t address, void* out, size_t size) {
    if (!readable(address, size)) return false;
    return size <= 4096 ? readFast(address, out, size) : readSlow(address, out, size);
}

template <class T>
T get(uintptr_t address, T fallback = T{}) {
    T v{};
    return read(address, v) ? v : fallback;
}

inline uintptr_t pointer(uintptr_t address) { return get<uintptr_t>(address, 0); }

// inside the game's exe, where its vtables and functions are
inline bool inImage(uintptr_t p) {
    static uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    static size_t size = [] {
        auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        return size_t(reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew)->OptionalHeader.SizeOfImage);
    }();
    return p >= base && p < base + size;
}

// a page that was writable when it was asked about can be gone a moment later, when another thread frees it
inline bool copyGuarded(void* to, const void* from, size_t size) {
#ifdef _MSC_VER
    bool ok = true;
    probing++;
    __try {
        std::memcpy(to, from, size);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    probing--;
    return ok;
#else
    if (!guard::trapping()) return false;
    struct Copy {
        void* to;
        const void* from;
        size_t size;
    } c{to, from, size};
    probing++;
    bool ok = !guard::attempt([](void* p) {
        auto* c = static_cast<Copy*>(p);
        std::memcpy(c->to, c->from, c->size);
    }, &c);
    probing--;
    return ok;
#endif
}

template <class T>
bool write(uintptr_t address, const T& value) {
    // never force PAGE_EXECUTE_READWRITE on non-writable memory; game heap objects are already writable
    if (!writable(address, sizeof(T))) return false;
    return copyGuarded(reinterpret_cast<void*>(address), &value, sizeof(T));
}

// For addresses the game itself writes every frame, taken from its live structures just now (the world matrix on top
// of its stack). VirtualQuery walks the whole run of equal pages around an address, 113 us in a 64 MB one, and two
// pages that share a cache slot asked again on every write: 0.36 ms per dropped item. The fault handler alone covers
// a page that is gone or read-only.
template <class T>
bool writeLive(uintptr_t address, const T& value) {
    return readable(address, sizeof(T)) && copyGuarded(reinterpret_cast<void*>(address), &value, sizeof(T));
}

}
