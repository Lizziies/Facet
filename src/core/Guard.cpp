#include "Guard.hpp"
#include "Cost.hpp"
#include "Log.hpp"
#include "game/Memory.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <format>

namespace guard {

static thread_local bool failed = false;
static PVOID netHandle = nullptr;
static uintptr_t selfBase = 0;
static uintptr_t selfEnd = 0;
static std::atomic<int> faults{0};
static std::atomic<int> netFaults{0};
static std::atomic<unsigned long long> spent{0};
static thread_local int timedDepth = 0;

unsigned long long spentTicks() { return spent.load(std::memory_order_relaxed); }

Untimed::Untimed() { timedDepth++; }
Untimed::~Untimed() { timedDepth--; }

// MSVC refuses __try next to objects with destructors, so the timing is a plain enter/leave pair
static long long enter() {
    if (timedDepth++) return 0;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

static void leave(long long start, const char* where) {
    timedDepth--;
    if (!start) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    spent.fetch_add(static_cast<unsigned long long>(now.QuadPart - start), std::memory_order_relaxed);
    cost::add(where, now.QuadPart - start);
}

unsigned long long Rest::now() { return GetTickCount64(); }

void Rest::result(const char* where, bool ok) {
    if (ok) {
        if (failures_ >= limit) logger::info("{} works again", where);
        failures_ = 0;
        return;
    }
    if (++failures_ < limit) return;
    if (failures_ == limit) logger::warn("{} failed {} times in a row and rests, tried again every 5 s", where, limit);
    retryAt_ = now() + 5000;
}

struct SiteCount {
    std::atomic<uint64_t> hash{0};
    std::atomic<int> hits{0};
};
static std::array<SiteCount, 32> siteCounts{};

static uint64_t hashSite(const char* where) {
    uint64_t h = 0xcbf29ce484222325ull;
    if (!where) return 1;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(where); *p; ++p) h = (h ^ *p) * 0x100000001b3ull;
    return h ? h : 1;
}

void report(const char* where, const char* what) {
    failed = true;
    uint64_t h = hashSite(where);
    int siteHits = -1;
    for (auto& s : siteCounts) {
        uint64_t cur = s.hash.load(std::memory_order_acquire);
        if (cur == h) {
            siteHits = s.hits.fetch_add(1, std::memory_order_relaxed);
            break;
        }
        if (cur == 0 && s.hash.compare_exchange_strong(cur, h, std::memory_order_acq_rel)) {
            siteHits = s.hits.fetch_add(1, std::memory_order_relaxed);
            break;
        }
    }
    if (faults.fetch_add(1, std::memory_order_relaxed) < 128 && (siteHits < 0 || siteHits < 5))
        logger::error("fault in {}: {}", where ? where : "unknown", what);
}

struct Fault {
    DWORD code = 0;
    uintptr_t at = 0;
    bool access = false;
    ULONG_PTR kind = 0, touched = 0;

    void take(const EXCEPTION_RECORD& r) {
        code = r.ExceptionCode;
        at = reinterpret_cast<uintptr_t>(r.ExceptionAddress);
        access = code == EXCEPTION_ACCESS_VIOLATION && r.NumberParameters >= 2;
        if (access) kind = r.ExceptionInformation[0], touched = r.ExceptionInformation[1];
    }
};

static std::string place(uintptr_t at) {
    if (selfBase && at >= selfBase && at < selfEnd) return std::format("facet+0x{:X}", at - selfBase);
    if (mem::inImage(at)) return std::format("game+0x{:X}", at - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)));
    return std::format("0x{:X}", at);
}

static void report(const char* where, const Fault& f) {
    std::string what = std::format("exception 0x{:08X} at {}", unsigned(f.code), place(f.at));
    if (f.access) what += std::format(", {} 0x{:X}", f.kind == 0 ? "reading" : f.kind == 1 ? "writing" : "running", f.touched);
    report(where, what.c_str());
}

#ifdef _MSC_VER
static thread_local int guardedDepth = 0;

bool trapping() { return true; }

static int filter(const EXCEPTION_POINTERS* info, const char* where) {
    Fault f;
    f.take(*info->ExceptionRecord);
    report(where, f);
    return EXCEPTION_EXECUTE_HANDLER;
}

// a nested guard keeps its own result, the outer one only sees whether its own body failed
bool run(const char* where, void (*fn)(void*), void* ctx) {
    const long long start = enter();
    bool outer = failed;
    failed = false;
    bool ok = true;
    guardedDepth++;
    __try {
        fn(ctx);
    } __except (filter(GetExceptionInformation(), where)) {
        ok = false;
    }
    guardedDepth--;
    ok = ok && !failed;
    failed = outer;
    leave(start, where);
    return ok;
}
#else
// MinGW has no __try. A trap is set up with __builtin_setjmp on the guarded call's own frame, kept in a TLS slot
// (TlsGetValue never allocates, unlike thread_local under emutls), and a first-in-line vectored handler turns a
// hardware fault on that thread into a jump back to it. The frames between are dropped without their destructors,
// which is what /EHsc does as well; no Facet code holds a lock across a call into the game.
struct Trap {
    void* buf[5];
    Trap* prev;
    Fault* out;
    DWORD code;
};

static DWORD slot = TLS_OUT_OF_INDEXES;
static PVOID trapHandle = nullptr;
static std::atomic<int> activeTraps{0};

[[noreturn]] static void escape(Trap* t) { __builtin_longjmp(t->buf, 1); }

static bool recoverable(DWORD code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:
    case EXCEPTION_IN_PAGE_ERROR:
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_PRIV_INSTRUCTION:
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_INT_OVERFLOW:
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
    case EXCEPTION_DATATYPE_MISALIGNMENT: return true;
    default: return false;
    }
}

static LONG CALLBACK catcher(EXCEPTION_POINTERS* info) {
    if (slot == TLS_OUT_OF_INDEXES) return EXCEPTION_CONTINUE_SEARCH;
    auto* t = static_cast<Trap*>(TlsGetValue(slot));
    DWORD code = info->ExceptionRecord->ExceptionCode;
    if (!t || !recoverable(code)) return EXCEPTION_CONTINUE_SEARCH;
    TlsSetValue(slot, t->prev);
    t->code = code;
    if (t->out) t->out->take(*info->ExceptionRecord);
    // continue in escape(t) on fresh stack below the faulting frame, as if it had been called (rsp + 8 aligned)
    auto* c = info->ContextRecord;
    c->Rsp = ((c->Rsp - 0x400) & ~DWORD64(15)) - 8;
    c->Rcx = reinterpret_cast<DWORD64>(t);
    c->Rip = reinterpret_cast<DWORD64>(&escape);
    return EXCEPTION_CONTINUE_EXECUTION;
}

static void installTrap() {
    if (slot == TLS_OUT_OF_INDEXES) slot = TlsAlloc();
    if (slot != TLS_OUT_OF_INDEXES && !trapHandle) trapHandle = AddVectoredExceptionHandler(1, catcher);
}

static void removeTrap() {
    if (trapHandle) RemoveVectoredExceptionHandler(trapHandle);
    trapHandle = nullptr;
    if (slot != TLS_OUT_OF_INDEXES && activeTraps.load() == 0) {
        TlsFree(slot);
        slot = TLS_OUT_OF_INDEXES;
    }
}

__attribute__((noinline)) static DWORD attempt(void (*fn)(void*), void* ctx, Fault* out) {
    if (!trapHandle || slot == TLS_OUT_OF_INDEXES) {
        fn(ctx);
        return 0;
    }
    struct ActiveScope {
        ActiveScope() { activeTraps.fetch_add(1, std::memory_order_relaxed); }
        ~ActiveScope() { activeTraps.fetch_sub(1, std::memory_order_relaxed); }
    } active;
    Trap t{};
    t.out = out;
    t.prev = static_cast<Trap*>(TlsGetValue(slot));
    if (__builtin_setjmp(t.buf)) return t.code ? t.code : 1;
    struct Restore {
        Trap* prev;
        ~Restore() {
            if (slot != TLS_OUT_OF_INDEXES) TlsSetValue(slot, prev);
        }
    } restore{t.prev};
    TlsSetValue(slot, &t);
    fn(ctx);
    return 0;
}

DWORD attempt(void (*fn)(void*), void* ctx) { return attempt(fn, ctx, nullptr); }

bool trapping() { return trapHandle != nullptr; }

bool run(const char* where, void (*fn)(void*), void* ctx) {
    const long long start = enter();
    bool outer = failed;
    failed = false;
    Fault fault;
    DWORD code = attempt(fn, ctx, &fault);
    if (code) report(where, fault);
    bool ok = !code && !failed;
    failed = outer;
    leave(start, where);
    return ok;
}
#endif

static int collectCallers(uintptr_t sp, uintptr_t (&offsets)[8]) {
    if (!selfBase || selfEnd <= selfBase) return 0;
    auto* tib = reinterpret_cast<NT_TIB*>(NtCurrentTeb());
    auto low = reinterpret_cast<uintptr_t>(tib->StackLimit);
    auto top = reinterpret_cast<uintptr_t>(tib->StackBase);
    if (sp < low || sp >= top) return 0;
    int found = 0;
    uintptr_t p = sp & ~uintptr_t(7);
    if (p < low) p += 8;
    uintptr_t limit = std::min(top, p + 0x4000);
    for (; p + sizeof(uintptr_t) <= limit && found < 8; p += sizeof(uintptr_t)) {
        uintptr_t v = *reinterpret_cast<uintptr_t*>(p);
        if (v <= selfBase + 0x1000 || v >= selfEnd) continue;
        offsets[found++] = v - selfBase;
    }
    return found;
}

// Only logs. Faults that start in Facet's code are written down so a test log shows where; the game's own
// handling is never changed.
static LONG CALLBACK net(EXCEPTION_POINTERS* info) {
    thread_local bool handling = false;
    auto code = info->ExceptionRecord->ExceptionCode;
    if (handling || mem::probing || netFaults.load(std::memory_order_relaxed) >= 8 ||
        (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION))
        return EXCEPTION_CONTINUE_SEARCH;
#ifdef _MSC_VER
    if (guardedDepth > 0) return EXCEPTION_CONTINUE_SEARCH;
#endif
    handling = true;
    struct Reset {
        bool& f;
        ~Reset() { f = false; }
    } reset{handling};
    auto at = reinterpret_cast<uintptr_t>(info->ExceptionRecord->ExceptionAddress);
    bool inSelf = selfBase && at >= selfBase && at < selfEnd;
    uintptr_t offsets[8]{};
    int count = collectCallers(info->ContextRecord->Rsp, offsets);
    if ((inSelf || count > 0) && netFaults.fetch_add(1, std::memory_order_relaxed) < 8) {
        std::string trail;
        for (int i = 0; i < count; i++) trail += std::format("{}facet+0x{:X}", i ? " " : "", offsets[i]);
        logger::error("fault 0x{:08X} at 0x{:X} ({}), called from {}", unsigned(code), at, inSelf ? "facet" : "game",
                      trail.empty() ? "-" : trail);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void installNet() {
    HMODULE self = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&installNet), &self) &&
        self) {
        auto base = reinterpret_cast<uintptr_t>(self);
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew > 0 && dos->e_lfanew < 0x10000) {
            auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
            if (nt->Signature == IMAGE_NT_SIGNATURE) {
                selfBase = base;
                selfEnd = base + nt->OptionalHeader.SizeOfImage;
            }
        }
    }
    netHandle = AddVectoredExceptionHandler(1, net);
#ifndef _MSC_VER
    // registered after the net and first in line, so a fault inside a guarded call is taken back before it is logged
    installTrap();
#endif
}

void removeNet() {
#ifndef _MSC_VER
    removeTrap();
#endif
    if (netHandle) RemoveVectoredExceptionHandler(netHandle);
    netHandle = nullptr;
}

}
