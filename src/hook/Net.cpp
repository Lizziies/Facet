#include <winsock2.h>

#include "Net.hpp"
#include "Hook.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "net/Ping.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace net {

namespace {

enum Call { SendTo, RecvFrom, WsaSendTo, WsaRecvFrom, CallCount };

struct Target {
    const char* name;
    int args;
};
constexpr Target targets[CallCount] = {{"sendto", 6}, {"recvfrom", 6}, {"WSASendTo", 9}, {"WSARecvFrom", 9}};

// Two pages that are never freed: the slots each stub reads, the count of stubs inside Facet's reader and the unwind
// data that lets stack walks pass through a stub, then the stubs themselves, which turn read-only once written.
struct Page {
    void* original[CallCount];
    void* after[CallCount];
    volatile LONG64 busy;
    RUNTIME_FUNCTION functions[CallCount];
    uint8_t unwind[CallCount][16];
};
constexpr size_t codeAt = 0x1000, codeSize = 0x100, pageSize = 0x2000;

std::mutex lock;
uint8_t* page = nullptr;
std::array<void*, CallCount> real{};
std::vector<std::pair<void**, int>> patched;
bool hooked = false;
std::atomic<const char*> how{""};
std::atomic<bool> seen{false};

// what stats() worked out last, for the threads that find another one working it out
std::mutex reading;
std::atomic<bool> online{false};
std::atomic<float> live{-1.f}, server{-1.f}, jitter{-1.f}, loss{-1.f};
std::array<std::atomic<float>, ping::historySize> graph{};
std::atomic<bool> fromServer{false};
// reading only
uint64_t readAt = 0, minuteAt = 0;
bool toldAck = false, toldPong = false;
ping::Counts minuteCounts{};

Page& slots() { return *reinterpret_cast<Page*>(page); }
uint8_t* stub(int i) { return page + codeAt + size_t(i) * codeSize; }

struct Writer {
    uint8_t* p;
    void bytes(std::initializer_list<uint8_t> b) {
        for (uint8_t x : b) *p++ = x;
    }
    void u32(uint32_t v) {
        std::memcpy(p, &v, 4);
        p += 4;
    }
    // rip-relative from the end of a 4-byte displacement
    void rel(const void* target) { u32(uint32_t(reinterpret_cast<const uint8_t*>(target) - (p + 4))); }
};

// Calls the real function with the caller's arguments, then `after(args, result)` if that slot is set, and returns
// the real result. rbx keeps the result across the second call; the register arguments are still untouched when
// the real call is made. The stub counts itself in `busy` before it reads the slot and out after the call, so
// stop() can wait for every thread that already took Facet's reader.
size_t emit(int i) {
    const int n = targets[i].args, stackArgs = n - 4;
    const uint32_t out = 0x20 + 8 * stackArgs, save = out, frame = (out + 8 * n + 15) & ~15u;
    Writer w{stub(i)};
    w.bytes({0x53});
    w.bytes({0x48, 0x81, 0xEC});
    w.u32(frame);
    const uint8_t regs[4][3] = {{0x48, 0x89, 0x8C}, {0x48, 0x89, 0x94}, {0x4C, 0x89, 0x84}, {0x4C, 0x89, 0x8C}};
    for (int r = 0; r < 4; r++) {
        w.bytes({regs[r][0], regs[r][1], regs[r][2], 0x24});
        w.u32(save + 8 * r);
    }
    for (int a = 4; a < n; a++) {
        w.bytes({0x48, 0x8B, 0x84, 0x24});
        w.u32(frame + 16 + 8 * a);
        w.bytes({0x48, 0x89, 0x84, 0x24});
        w.u32(8 * a);
        w.bytes({0x48, 0x89, 0x84, 0x24});
        w.u32(save + 8 * a);
    }
    w.bytes({0xFF, 0x15});
    w.rel(&slots().original[i]);
    w.bytes({0x48, 0x89, 0xC3});
    w.bytes({0xF0, 0x48, 0xFF, 0x05});
    w.rel(const_cast<LONG64*>(&slots().busy));
    w.bytes({0x4C, 0x8B, 0x15});
    w.rel(&slots().after[i]);
    w.bytes({0x4D, 0x85, 0xD2, 0x74, 14});
    w.bytes({0x48, 0x8D, 0x8C, 0x24});
    w.u32(save);
    w.bytes({0x48, 0x89, 0xC2, 0x41, 0xFF, 0xD2});
    w.bytes({0xF0, 0x48, 0xFF, 0x0D});
    w.rel(const_cast<LONG64*>(&slots().busy));
    w.bytes({0x48, 0x89, 0xD8});
    w.bytes({0x48, 0x81, 0xC4});
    w.u32(frame);
    w.bytes({0x5B, 0xC3});

    // push rbx ends at 1, sub rsp at 8
    uint8_t* u = slots().unwind[i];
    std::memset(u, 0, 16);
    u[0] = 1;
    u[1] = 8;
    if (frame <= 128) {
        u[2] = 2;
        u[4] = 8;
        u[5] = uint8_t(2 | ((frame - 8) / 8) << 4);
        u[6] = 1;
        u[7] = 0x30;
    } else {
        u[2] = 3;
        u[4] = 8;
        u[5] = 1;
        u[6] = uint8_t(frame / 8);
        u[7] = uint8_t(frame / 8 >> 8);
        u[8] = 1;
        u[9] = 0x30;
    }
    auto& f = slots().functions[i];
    f.BeginAddress = DWORD(stub(i) - page);
    f.EndAddress = DWORD(w.p - page);
    f.UnwindData = DWORD(u - page);
    return size_t(w.p - stub(i));
}

uint32_t peerOf(const sockaddr* a) {
    if (!a) return 0;
    const auto* b = reinterpret_cast<const uint8_t*>(a);
    uint32_t h = 2166136261u;
    auto mix = [&](const uint8_t* p, size_t len) {
        for (size_t i = 0; i < len; i++) h = (h ^ p[i]) * 16777619u;
    };
    if (a->sa_family == AF_INET) mix(b + 2, 6);
    else if (a->sa_family == AF_INET6) {
        mix(b + 2, 2);
        mix(b + 8, 16);
    } else return 0;
    return h ? h : 1;
}

template <class F>
void guarded(const char* where, F&& f) {
    hook::Active active;
    const DWORD error = GetLastError();
    guard::call(where, f);
    SetLastError(error);
}

int asInt(uint64_t v) { return int(int32_t(uint32_t(v))); }

template <class T>
T* as(uint64_t v) {
    return reinterpret_cast<T*>(uintptr_t(v));
}

void talks(const char* call) {
    if (!seen.exchange(true)) logger::info("ping: the game talks to a server through {}", call);
}

void afterSendTo(const uint64_t* a, int64_t r) {
    if (asInt(uint64_t(r)) <= 0) return;
    guarded("net sendto", [&] {
        if (ping::sent(as<uint8_t>(a[1]), size_t(asInt(uint64_t(r))), peerOf(as<sockaddr>(a[4])), micros())) talks("sendto");
    });
}

void afterRecvFrom(const uint64_t* a, int64_t r) {
    if (asInt(uint64_t(r)) <= 0) return;
    guarded("net recvfrom", [&] { ping::received(as<uint8_t>(a[1]), size_t(asInt(uint64_t(r))), peerOf(as<sockaddr>(a[4])), micros()); });
}

// a buffer list can hold a datagram in parts; the header and the first frames sit in the first part
const WSABUF* firstBuffer(uint64_t buffers, uint64_t count) {
    return uint32_t(count) ? as<const WSABUF>(buffers) : nullptr;
}

void afterWsaSendTo(const uint64_t* a, int64_t r) {
    if (asInt(uint64_t(r)) != 0 && GetLastError() != WSA_IO_PENDING) return;
    guarded("net WSASendTo", [&] {
        const WSABUF* b = firstBuffer(a[1], a[2]);
        if (b && b->buf && ping::sent(reinterpret_cast<const uint8_t*>(b->buf), b->len, peerOf(as<sockaddr>(a[5])), micros()))
            talks("WSASendTo");
    });
}

// an overlapped receive that is still pending has no data yet and is left out
void afterWsaRecvFrom(const uint64_t* a, int64_t r) {
    if (asInt(uint64_t(r)) != 0 || !a[3]) return;
    guarded("net WSARecvFrom", [&] {
        const WSABUF* b = firstBuffer(a[1], a[2]);
        const DWORD got = *as<DWORD>(a[3]);
        if (b && b->buf && got) ping::received(reinterpret_cast<const uint8_t*>(b->buf), std::min<DWORD>(got, b->len), peerOf(as<sockaddr>(a[5])), micros());
    });
}

using After = void (*)(const uint64_t*, int64_t);
constexpr After afters[CallCount] = {afterSendTo, afterRecvFrom, afterWsaSendTo, afterWsaRecvFrom};

bool build() {
    if (page) return true;
    HMODULE ws = GetModuleHandleW(L"ws2_32.dll");
    if (!ws) return false;
    for (int i = 0; i < CallCount; i++) real[size_t(i)] = reinterpret_cast<void*>(GetProcAddress(ws, targets[i].name));
    auto* p = static_cast<uint8_t*>(VirtualAlloc(nullptr, pageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!p) return false;
    for (int i = 0; i < CallCount; i++) {
        reinterpret_cast<Page*>(p)->original[i] = real[size_t(i)];
        reinterpret_cast<Page*>(p)->after[i] = nullptr;
    }
    page = p;
    for (int i = 0; i < CallCount; i++) emit(i);
    DWORD old = 0;
    if (!VirtualProtect(page + codeAt, pageSize - codeAt, PAGE_EXECUTE_READ, &old)) {
        logger::warn("net: stub page could not be made executable");
        VirtualFree(page, 0, MEM_RELEASE);
        page = nullptr;
        return false;
    }
    FlushInstructionCache(GetCurrentProcess(), page + codeAt, pageSize - codeAt);
    if (!RtlAddFunctionTable(slots().functions, CallCount, DWORD64(page))) logger::warn("net: stub unwind data not registered");
    return true;
}

template <class F>
void eachSlot(HMODULE m, F&& f) {
    auto* base = reinterpret_cast<uint8_t*>(m);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    auto& dirs = nt->OptionalHeader.DataDirectory;
    const auto& imports = dirs[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (imports.VirtualAddress)
        for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + imports.VirtualAddress); d->Name; d++)
            for (auto* t = reinterpret_cast<void**>(base + d->FirstThunk); *t; t++) f(t);
    // delay-loaded imports hold the real address once the game has made its first call
    const auto& delayed = dirs[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
    if (delayed.VirtualAddress)
        for (auto* d = reinterpret_cast<IMAGE_DELAYLOAD_DESCRIPTOR*>(base + delayed.VirtualAddress); d->DllNameRVA; d++)
            for (auto* t = reinterpret_cast<void**>(base + d->ImportAddressTableRVA); *t; t++) f(t);
}

bool swap(void** slot, void* from, void* to) {
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    bool ok = InterlockedCompareExchangePointer(slot, to, from) == from;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return ok;
}

int patchImports() {
    int found = 0;
    guard::call("net imports", [&] {
        eachSlot(GetModuleHandleW(nullptr), [&](void** slot) {
            for (int i = 0; i < CallCount; i++) {
                if (!real[size_t(i)] || *slot != real[size_t(i)]) continue;
                if (swap(slot, real[size_t(i)], stub(i))) {
                    patched.push_back({slot, i});
                    found |= 1 << i;
                }
            }
        });
    });
    return found;
}

void unpatch() {
    for (auto [slot, i] : patched) swap(slot, stub(i), real[size_t(i)]);
    patched.clear();
}

bool hookExports() {
    int in = hook::installAll({
        hook::spec("ws2_32 sendto", real[SendTo], reinterpret_cast<void*>(stub(SendTo)), &slots().original[SendTo]),
        hook::spec("ws2_32 recvfrom", real[RecvFrom], reinterpret_cast<void*>(stub(RecvFrom)), &slots().original[RecvFrom]),
        hook::spec("ws2_32 WSASendTo", real[WsaSendTo], reinterpret_cast<void*>(stub(WsaSendTo)), &slots().original[WsaSendTo]),
        hook::spec("ws2_32 WSARecvFrom", real[WsaRecvFrom], reinterpret_cast<void*>(stub(WsaRecvFrom)), &slots().original[WsaRecvFrom]),
    });
    return in > 0;
}

LARGE_INTEGER frequency() {
    static const LARGE_INTEGER f = [] {
        LARGE_INTEGER v;
        QueryPerformanceFrequency(&v);
        return v;
    }();
    return f;
}

const LARGE_INTEGER started = [] {
    LARGE_INTEGER v;
    QueryPerformanceCounter(&v);
    return v;
}();

std::string names(int mask) {
    std::string s;
    for (int i = 0; i < CallCount; i++) {
        if (!(mask & 1 << i)) continue;
        if (!s.empty()) s += ", ";
        s += targets[i].name;
    }
    return s;
}

void publish(const ping::Stats& s) {
    online = s.online;
    live = s.live;
    server = s.server;
    jitter = s.jitter;
    loss = s.loss;
    const float* h = ping::history();
    for (size_t i = 0; i < ping::historySize; i++) graph[i].store(h[i], std::memory_order_relaxed);
}

// no addresses, only how the connection was timed, so a test session can tell the two round trips apart
void note(const ping::Stats& s, uint64_t us) {
    if (s.live >= 0.f && !toldAck) {
        toldAck = true;
        logger::info("ping: first round trip from acks, {:.0f} ms", s.live);
    }
    if (s.server >= 0.f && !toldPong) {
        toldPong = true;
        logger::info("ping: first round trip from a pong, {:.0f} ms", s.server);
    }
    if (!minuteAt) {
        minuteAt = us;
        minuteCounts = ping::counts();
        return;
    }
    if (us - minuteAt < 60'000'000) return;
    const ping::Counts c = ping::counts();
    if (s.online)
        logger::info("ping: live {:.1f} ms, server {:.1f} ms, jitter {:.1f} ms, loss {:.1f} %; a minute: {} out, {} in, {} acks, {} pongs, {} naks",
                     s.live, s.server, s.jitter, s.loss, c.out - minuteCounts.out, c.in - minuteCounts.in, c.acks - minuteCounts.acks,
                     c.pongs - minuteCounts.pongs, c.naksIn + c.naksOut - minuteCounts.naksIn - minuteCounts.naksOut);
    minuteAt = us;
    minuteCounts = c;
}

}

uint64_t micros() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const uint64_t d = uint64_t(now.QuadPart - started.QuadPart), f = uint64_t(frequency().QuadPart);
    return d / f * 1'000'000 + d % f * 1'000'000 / f;
}

// sendto and recvfrom (or their WSA forms) both have to be reached; a game that calls one of them through a pointer
// gets the hooks instead
bool start() {
    std::scoped_lock g(lock);
    if (*how.load()) return true;
    if (!build()) {
        logger::warn("ping: ws2_32 is not loaded, the socket calls could not be hooked");
        return false;
    }
    ping::reset();
    for (int i = 0; i < CallCount; i++) slots().after[i] = reinterpret_cast<void*>(afters[i]);
    if (hooked) {
        how = "hooks";
        return true;
    }
    const int found = patchImports();
    const int sends = 1 << SendTo | 1 << WsaSendTo, receives = 1 << RecvFrom | 1 << WsaRecvFrom;
    if ((found & sends) && (found & receives)) {
        how = "import table";
        logger::info("ping: reading the game's datagrams through its import table ({})", names(found));
        return true;
    }
    unpatch();
    if (hookExports()) {
        hooked = true;
        how = "hooks";
        if (found) logger::info("ping: the game's import table has only {}, reading through hooks on ws2_32", names(found));
        else logger::info("ping: the game's import table has no socket calls, reading through hooks on ws2_32");
        return true;
    }
    for (int i = 0; i < CallCount; i++) slots().after[i] = nullptr;
    logger::warn("ping: the game's socket calls could not be hooked, the display stays empty");
    return false;
}

void stop() {
    std::scoped_lock g(lock);
    if (!page) return;
    for (int i = 0; i < CallCount; i++) InterlockedExchangePointer(&slots().after[i], nullptr);
    unpatch();
    how = "";
    // a thread that counted itself in before the slots were cleared may still be on its way into the reader
    for (int i = 0; i < 300 && InterlockedCompareExchange64(&slots().busy, 0, 0); i++) Sleep(1);
}

bool watching() { return *how.load(); }

const char* route() { return how.load(); }

// Whoever asks first in a frame works the numbers out; the rest take what it published. A thread never waits here,
// so the game's tick and the overlay can both ask.
ping::Stats stats() {
    ping::Stats s;
    if (!watching()) return s;
    std::unique_lock l(reading, std::try_to_lock);
    if (l) {
        const uint64_t us = micros();
        if (us - readAt >= 4'000 || !readAt) {
            readAt = us;
            s = ping::update(us);
            publish(s);
            note(s, us);
            return s;
        }
    }
    s.online = online;
    s.live = live;
    s.server = server;
    s.jitter = jitter;
    s.loss = loss;
    return s;
}

int ping() {
    const ping::Stats s = stats();
    if (!s.online) return -1;
    const float first = fromServer ? s.server : s.live, second = fromServer ? s.live : s.server;
    const float ms = first >= 0.f ? first : second;
    return ms >= 0.f ? int(std::lround(ms)) : -1;
}

void preferServer(bool on) { fromServer = on; }

void history(float (&out)[ping::historySize]) {
    for (size_t i = 0; i < ping::historySize; i++) out[i] = graph[i].load(std::memory_order_relaxed);
}

}
