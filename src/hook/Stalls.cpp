#include "Stalls.hpp"
#include "core/Log.hpp"
#include "game/UiWork.hpp"
#include "game/World.hpp"

#include <intrin.h>
#include <psapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <format>
#include <string>
#include <vector>

namespace stalls {

namespace {

constexpr double stallMs = 40.0;
constexpr int samplesPerStall = 3;
constexpr int stallsPerMinute = 4;
constexpr size_t maxFrames = 48;
constexpr size_t stackWords = 16384;

std::atomic<long long> lastFrame{0};
// The worker can come back long after the stall ended, so the present that ended it notes its own time.
std::atomic<long long> watched{0}, watchedEnd{0};
std::atomic<DWORD> renderId{0};
std::atomic<HWND> gameWindow{nullptr};

LARGE_INTEGER qpf{};

struct Thread {
    DWORD id = 0;
    HANDLE handle = nullptr;
    uintptr_t stackBase = 0;
    ULONG64 cycles = 0, minuteCycles = 0;
};
Thread game, render;

using Trace = std::array<DWORD64, maxFrames>;
struct Sample {
    double at = 0.0;
    Trace game{}, render{};
};
struct Stall {
    bool active = false;
    long long frame = 0;
    unsigned long long tsc = 0;
    int samples = 0;
    std::array<Sample, samplesPerStall> taken{};
};
Stall stall;

// Filled while a thread is suspended, so nothing there may allocate or take a lock the thread could hold.
std::array<DWORD64, stackWords> gameStack, renderStack;

struct Module {
    uintptr_t base = 0, end = 0;
    std::string name;
};
std::vector<Module> modules;

// Hybrid CPUs have cores of different classes; a higher efficiency class is a faster core.
std::vector<std::pair<unsigned, BYTE>> coreClass;
BYTE fastest = 0;
bool hybrid = false;
unsigned fastSamples = 0, coreSamples = 0;

int loggedThisMinute = 0;
ULONGLONG minuteStart = 0;
unsigned long long minuteTsc = 0;

struct BasicInfo {
    LONG exitStatus;
    void* teb;
    void* clientId[2];
    ULONG_PTR affinity;
    LONG priority, basePriority;
};
using QueryThread = LONG(NTAPI*)(HANDLE, int, void*, ULONG, ULONG*);

using CpuSets = BOOL(WINAPI*)(SYSTEM_CPU_SET_INFORMATION*, ULONG, ULONG*, HANDLE, ULONG);

void loadCores() {
    const auto query = reinterpret_cast<CpuSets>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetSystemCpuSetInformation"));
    ULONG size = 0;
    if (!query) return;
    query(nullptr, 0, &size, GetCurrentProcess(), 0);
    std::vector<BYTE> buffer(size);
    if (!size || !query(reinterpret_cast<SYSTEM_CPU_SET_INFORMATION*>(buffer.data()), size, &size, GetCurrentProcess(), 0))
        return;
    BYTE slowest = 0xff;
    for (ULONG at = 0; at + sizeof(DWORD) * 2 <= size;) {
        auto* info = reinterpret_cast<SYSTEM_CPU_SET_INFORMATION*>(buffer.data() + at);
        if (!info->Size) break;
        if (info->Type == CpuSetInformation) {
            const auto& set = info->CpuSet;
            coreClass.push_back({unsigned(set.Group) << 8 | set.LogicalProcessorIndex, set.EfficiencyClass});
            fastest = std::max(fastest, set.EfficiencyClass);
            slowest = std::min(slowest, set.EfficiencyClass);
        }
        at += info->Size;
    }
    hybrid = !coreClass.empty() && fastest != slowest;
    const auto fast = std::count_if(coreClass.begin(), coreClass.end(), [](auto& c) { return c.second == fastest; });
    logger::info("cpu: {} logical processors, {}", coreClass.size(),
                 hybrid ? std::format("{} of them in the fastest class", fast) : std::string("all of one class"));
}

void noteCore() {
    if (!hybrid || !game.id) return;
    const unsigned cpu = world::tickProcessor();
    for (auto& [id, cls] : coreClass) {
        if (id != cpu) continue;
        ++coreSamples;
        if (cls == fastest) ++fastSamples;
        return;
    }
}

bool read(uintptr_t at, void* out, size_t size) {
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), out, size, &got) && got == size;
}

// NT_TIB keeps StackBase at +8 of the TEB
uintptr_t stackBaseOf(HANDLE thread) {
    static auto query = reinterpret_cast<QueryThread>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread"));
    BasicInfo info{};
    uintptr_t base = 0;
    if (!query || query(thread, 0, &info, sizeof info, nullptr) < 0 || !info.teb) return 0;
    return read(reinterpret_cast<uintptr_t>(info.teb) + 8, &base, sizeof base) ? base : 0;
}

ULONG64 cyclesOf(const Thread& t) {
    ULONG64 c = 0;
    if (t.handle) QueryThreadCycleTime(t.handle, &c);
    return c;
}

// The game presents from more than one thread, so the render thread is the one that presented last when a stall
// begins; the game thread is the one the local player ticks on.
bool track(Thread& t, DWORD id) {
    if (t.id == id) return false;
    if (t.handle) CloseHandle(t.handle);
    t = Thread{};
    if (!id || id == GetCurrentThreadId()) return false;
    t.handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, id);
    if (!t.handle) return false;
    t.id = id;
    t.stackBase = stackBaseOf(t.handle);
    t.minuteCycles = cyclesOf(t);
    return true;
}

size_t capture(const Thread& t, std::array<DWORD64, stackWords>& stack, DWORD64& rip) {
    if (!t.handle || !t.stackBase) return 0;
    if (SuspendThread(t.handle) == DWORD(-1)) return 0;
    CONTEXT ctx{};
    ctx.ContextFlags = CONTEXT_CONTROL;
    size_t words = 0;
    if (GetThreadContext(t.handle, &ctx)) {
        rip = ctx.Rip;
        uintptr_t at = ctx.Rsp & ~uintptr_t(7);
        while (words < stack.size() && at < t.stackBase) {
            const uintptr_t pageEnd = std::min((at | 0xfff) + 1, t.stackBase);
            const size_t want = std::min<size_t>((pageEnd - at) / 8, stack.size() - words);
            if (!want || !read(at, &stack[words], want * 8)) break;
            words += want;
            at = pageEnd;
        }
    }
    ResumeThread(t.handle);
    return words;
}

std::string narrow(const wchar_t* w) {
    char out[MAX_PATH * 3];
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, sizeof out, nullptr, nullptr);
    return n > 0 ? std::string(out) : std::string("?");
}

// base names only, never a path
void loadModules() {
    modules.clear();
    HMODULE list[1024];
    DWORD needed = 0;
    if (!EnumProcessModules(GetCurrentProcess(), list, sizeof list, &needed)) return;
    const size_t count = std::min<size_t>(needed / sizeof(HMODULE), std::size(list));
    for (size_t i = 0; i < count; ++i) {
        MODULEINFO info{};
        wchar_t name[MAX_PATH];
        if (!GetModuleInformation(GetCurrentProcess(), list[i], &info, sizeof info)) continue;
        if (!GetModuleBaseNameW(GetCurrentProcess(), list[i], name, MAX_PATH)) continue;
        const auto base = reinterpret_cast<uintptr_t>(info.lpBaseOfDll);
        modules.push_back({base, base + info.SizeOfImage, narrow(name)});
    }
}

const Module* moduleOf(uintptr_t a) {
    for (auto& m : modules)
        if (a >= m.base && a < m.end) return &m;
    return nullptr;
}

bool executable(uintptr_t a) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<void*>(a), &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) return false;
    return mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
}

// A stack value counts as a return address when it points into a module's code right behind a call: E8 rel32, or
// FF /2 in any of its register and memory forms within the last seven bytes.
bool afterCall(uintptr_t a) {
    if (a < 8 || !moduleOf(a) || !executable(a - 1)) return false;
    unsigned char b[8];
    if (!read(a - 8, b, sizeof b)) return false;
    if (b[3] == 0xE8) return true;
    for (int k = 2; k <= 7; ++k)
        if (b[8 - k] == 0xFF && (b[9 - k] & 0x38) == 0x10) return true;
    return false;
}

Trace trace(DWORD64 rip, const std::array<DWORD64, stackWords>& stack, size_t words) {
    Trace t{};
    if (!rip) return t;
    t[0] = rip;
    size_t n = 1;
    for (size_t i = 0; i < words && n < t.size(); ++i)
        if (stack[i] != t[n - 1] && afterCall(stack[i])) t[n++] = stack[i];
    return t;
}

std::string where(DWORD64 a) {
    if (auto m = moduleOf(a)) return std::format("{}+0x{:X}", m->name, a - m->base);
    return std::format("0x{:X}", a);
}

std::string describe(const Trace& t) {
    if (!t[0]) return "not seen";
    std::string out;
    for (auto a : t) {
        if (!a) break;
        if (!out.empty()) out += " < ";
        out += where(a);
    }
    return out;
}

void sample(double at) {
    const int priority = GetThreadPriority(GetCurrentThread());
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    DWORD64 gameRip = 0, renderRip = 0;
    const size_t gameWords = capture(game, gameStack, gameRip);
    const size_t renderWords = render.id != game.id ? capture(render, renderStack, renderRip) : 0;
    SetThreadPriority(GetCurrentThread(), priority);
    auto& s = stall.taken[stall.samples++];
    s.at = at;
    s.game = trace(gameRip, gameStack, gameWords);
    s.render = trace(renderRip, renderStack, renderWords);
}

void begin(long long frame, double gap) {
    watchedEnd.store(0, std::memory_order_relaxed);
    watched.store(frame, std::memory_order_release);
    track(render, renderId.load(std::memory_order_relaxed));
    loadModules();
    stall = Stall{};
    stall.active = true;
    stall.frame = frame;
    stall.tsc = __rdtsc();
    game.cycles = cyclesOf(game);
    render.cycles = cyclesOf(render);
    sample(gap);
}

// thread cycles and the TSC count the same reference clock
std::string busy(const Thread& t, ULONG64 since, double tsc) {
    if (!t.handle || tsc <= 0.0) return "not tracked";
    return std::format("{}%", std::lround(100.0 * double(cyclesOf(t) - since) / tsc));
}

void finish(long long next) {
    stall.active = false;
    watched.store(0, std::memory_order_relaxed);
    if (const long long end = watchedEnd.load(std::memory_order_acquire); end > stall.frame) next = end;
    ++loggedThisMinute;
    const double ms = double(next - stall.frame) * 1000.0 / double(qpf.QuadPart);
    const double tsc = double(__rdtsc() - stall.tsc);
    const bool shared = game.id && game.id == render.id;
    logger::info("stall {:.0f} ms: game thread busy {}, render thread {} after the first {:.0f} ms; ui: {}; {}", ms,
                 busy(game, game.cycles, tsc), shared ? "is the same thread" : "busy " + busy(render, render.cycles, tsc),
                 stall.taken[0].at, uiwork::during(stall.frame, next), uiwork::asksAround(stall.frame, next));
    for (int i = 0; i < stall.samples; ++i) {
        const auto& s = stall.taken[i];
        logger::info("stall at {:.0f} ms, game: {}", s.at, describe(s.game));
        if (!shared) logger::info("stall at {:.0f} ms, render: {}", s.at, describe(s.render));
    }
}

void minute() {
    const ULONGLONG now = GetTickCount64();
    if (!minuteStart || now - minuteStart >= 60000) {
        if (minuteStart) {
            const double tsc = double(__rdtsc() - minuteTsc);
            std::string cores;
            if (coreSamples) cores = std::format(", its ticks on the fastest cores {}%", fastSamples * 100 / coreSamples);
            logger::info("threads: game thread busy {} over the last minute{}", busy(game, game.minuteCycles, tsc), cores);
        }
        minuteStart = now;
        minuteTsc = __rdtsc();
        game.minuteCycles = cyclesOf(game);
        fastSamples = coreSamples = 0;
        loggedThisMinute = 0;
    }
}

}

void frame(HWND window) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    renderId.store(GetCurrentThreadId(), std::memory_order_relaxed);
    gameWindow.store(window, std::memory_order_relaxed);
    const long long prev = lastFrame.exchange(now.QuadPart, std::memory_order_acq_rel);
    if (prev && prev == watched.load(std::memory_order_acquire)) watchedEnd.store(now.QuadPart, std::memory_order_release);
}

void watch() {
    if (!qpf.QuadPart) {
        QueryPerformanceFrequency(&qpf);
        loadCores();
    }
    if (!stall.active && track(game, world::tickThread()))
        logger::info("stalls: watching the game thread, priority {}", GetThreadPriority(game.handle));
    minute();
    noteCore();
    const long long last = lastFrame.load(std::memory_order_acquire);
    if (!last) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const double gap = double(now.QuadPart - last) * 1000.0 / double(qpf.QuadPart);
    if (stall.active) {
        if (last != stall.frame) return finish(last);
        if (stall.samples < samplesPerStall && gap >= stallMs * (stall.samples + 1)) sample(gap);
        return;
    }
    if (gap < stallMs || loggedThisMinute >= stallsPerMinute) return;
    if (GetForegroundWindow() != gameWindow.load(std::memory_order_relaxed)) return;
    begin(last, gap);
}

DWORD renderThread() { return renderId.load(std::memory_order_relaxed); }

void close() {
    for (auto* t : {&game, &render}) {
        if (t->handle) CloseHandle(t->handle);
        *t = Thread{};
    }
}

}
