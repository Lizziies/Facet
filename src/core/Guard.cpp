#include "Guard.hpp"
#include "Log.hpp"
#include "game/Memory.hpp"

#include <windows.h>

#include <atomic>
#include <format>

namespace guard {

static thread_local bool failed = false;
static PVOID netHandle = nullptr;
static HMODULE self = nullptr;
static std::atomic<int> faults{0};

void report(const char* where, const char* what) {
    failed = true;
    if (faults++ < 50) logger::error("fault in {}: {}", where, what);
}

#ifdef _MSC_VER
static int filter(unsigned code, const char* where) {
    report(where, std::format("exception 0x{:08X}", code).c_str());
    return EXCEPTION_EXECUTE_HANDLER;
}

// a nested guard keeps its own result, the outer one only sees whether its own body failed
bool run(const char* where, void (*fn)(void*), void* ctx) {
    bool outer = failed;
    failed = false;
    bool ok = true;
    __try {
        fn(ctx);
    } __except (filter(GetExceptionCode(), where)) {
        ok = false;
    }
    ok = ok && !failed;
    failed = outer;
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
    DWORD code;
};

static DWORD slot = TLS_OUT_OF_INDEXES;
static PVOID trapHandle = nullptr;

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
}

__attribute__((noinline)) DWORD attempt(void (*fn)(void*), void* ctx) {
    if (!trapHandle) {
        fn(ctx);
        return 0;
    }
    Trap t{};
    t.prev = static_cast<Trap*>(TlsGetValue(slot));
    if (__builtin_setjmp(t.buf)) return t.code ? t.code : 1;
    TlsSetValue(slot, &t);
    fn(ctx);
    TlsSetValue(slot, t.prev);
    return 0;
}

bool trapping() { return trapHandle != nullptr; }

bool run(const char* where, void (*fn)(void*), void* ctx) {
    bool outer = failed;
    failed = false;
    DWORD code = attempt(fn, ctx);
    if (code) report(where, std::format("exception 0x{:08X}", unsigned(code)).c_str());
    bool ok = !code && !failed;
    failed = outer;
    return ok;
}
#endif

static std::string callers(uintptr_t sp) {
    auto base = reinterpret_cast<uintptr_t>(self);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    uintptr_t end = base + nt->OptionalHeader.SizeOfImage;
    auto top = reinterpret_cast<uintptr_t>(reinterpret_cast<NT_TIB*>(NtCurrentTeb())->StackBase);
    std::string out;
    int found = 0;
    for (uintptr_t p = sp & ~uintptr_t(7); p + 8 <= top && p < sp + 0x4000 && found < 8; p += 8) {
        uintptr_t v = *reinterpret_cast<uintptr_t*>(p);
        if (v <= base + 0x1000 || v >= end) continue;
        out += std::format("{}facet+0x{:X}", found++ ? " " : "", v - base);
    }
    return out;
}

// Only logs. Faults that start in Facet's code are written down so a test log shows where; the game's own
// handling is never changed.
static LONG CALLBACK net(EXCEPTION_POINTERS* info) {
    thread_local bool handling = false;
    auto code = info->ExceptionRecord->ExceptionCode;
    if (handling || mem::probing || (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION))
        return EXCEPTION_CONTINUE_SEARCH;
    handling = true;
    auto at = reinterpret_cast<uintptr_t>(info->ExceptionRecord->ExceptionAddress);
    HMODULE owner = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(at), &owner);
    std::string trail = callers(info->ContextRecord->Rsp);
    if ((owner == self || !trail.empty()) && faults++ < 8)
        logger::error("fault 0x{:08X} at 0x{:X} ({}), called from {}", unsigned(code), at, owner == self ? "facet" : "game",
                      trail.empty() ? "-" : trail);
    handling = false;
    return EXCEPTION_CONTINUE_SEARCH;
}

void installNet() {
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&installNet), &self);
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
