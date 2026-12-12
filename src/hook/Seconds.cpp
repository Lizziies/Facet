#include "Seconds.hpp"
#include "Frames.hpp"
#include "Stalls.hpp"
#include "core/Log.hpp"
#include "game/World.hpp"
#include "modules/UiBoost.hpp"

#include <windows.h>
#include <intrin.h>
#include <psapi.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <string>

namespace seconds {

namespace {

struct Thread {
    DWORD id = 0;
    HANDLE handle = nullptr;
    ULONG64 cycles = 0;
};
Thread game, render;

ULONGLONG nextAt = 0;
unsigned long long tscAt = 0, ticksAt = 0;
ULONGLONG sysIdle = 0, sysTotal = 0, procTime = 0, wallAt = 0;
DWORD faultsAt = 0;
unsigned processors = 0;

ULONGLONG value(const FILETIME& f) { return ULONGLONG(f.dwHighDateTime) << 32 | f.dwLowDateTime; }

ULONG64 cyclesOf(const Thread& t) {
    ULONG64 c = 0;
    if (t.handle) QueryThreadCycleTime(t.handle, &c);
    return c;
}

void track(Thread& t, DWORD id) {
    if (t.id == id) return;
    if (t.handle) CloseHandle(t.handle);
    t = Thread{};
    if (!id) return;
    t.handle = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, id);
    t.id = t.handle ? id : 0;
    t.cycles = cyclesOf(t);
}

// thread cycles and the TSC count the same reference clock
std::string busy(Thread& t, double tsc) {
    if (!t.handle || tsc <= 0.0) return "-";
    const ULONG64 now = cyclesOf(t);
    const auto share = std::lround(100.0 * double(now - t.cycles) / tsc);
    t.cycles = now;
    return std::format("{}%", share);
}

// Four dependent multiplies take twelve cycles on current x64 cores (Zen 4 and Intel alike, three each; adds are not
// used because newer Intel cores fold immediate adds), so the time for a fixed count, so the time for a fixed count gives the clock the core
// Facet's thread runs on reaches right now. Power, thermal or PBO limits show up here as a lower number.
double clockMhz() {
#if defined(__GNUC__)
    LARGE_INTEGER qpf, a, b;
    QueryPerformanceFrequency(&qpf);
    double best = 0.0;
    for (int run = 0; run < 4; ++run) {
        unsigned long long x = 0, n = run ? 40000 : 100000;
        const unsigned long long cycles = n * 12;
        QueryPerformanceCounter(&a);
        asm volatile("1:\n\timul %0, %0\n\timul %0, %0\n\timul %0, %0\n\timul %0, %0\n\tdec %1\n\tjnz 1b"
                     : "+r"(x), "+r"(n));
        QueryPerformanceCounter(&b);
        const double us = double(b.QuadPart - a.QuadPart) * 1e6 / double(qpf.QuadPart);
        if (run && us > 0.0) best = std::max(best, double(cycles) / us);
    }
    return best;
#else
    return 0.0;
#endif
}

std::string cpuUse() {
    FILETIME idle, kernel, user, created, exited, pk, pu, now;
    if (!GetSystemTimes(&idle, &kernel, &user) || !GetProcessTimes(GetCurrentProcess(), &created, &exited, &pk, &pu))
        return "cpu use not readable";
    GetSystemTimeAsFileTime(&now);
    const ULONGLONG i = value(idle), total = value(kernel) + value(user), proc = value(pk) + value(pu), wall = value(now);
    std::string out = "cpu use not readable";
    if (sysTotal && total > sysTotal && wall > wallAt && processors) {
        const double sys = 100.0 * (1.0 - double(i - sysIdle) / double(total - sysTotal));
        const double game = 100.0 * double(proc - procTime) / (double(wall - wallAt) * processors);
        out = std::format("system {:.0f}%, game {:.0f}%, others {:.0f}%", sys, game, std::max(0.0, sys - game));
    }
    sysIdle = i;
    sysTotal = total;
    procTime = proc;
    wallAt = wall;
    return out;
}

std::string memory() {
    PROCESS_MEMORY_COUNTERS_EX c{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c), sizeof c))
        return "memory not readable";
    DWORD handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handles);
    const DWORD faults = faultsAt ? c.PageFaultCount - faultsAt : 0;
    faultsAt = c.PageFaultCount;
    return std::format("working set {} MB, private {} MB, {} handles, {} page faults, video {} MB", c.WorkingSetSize >> 20,
                       c.PrivateUsage >> 20, handles, faults, frames::videoMb());
}

}

void tick() {
    const ULONGLONG now = GetTickCount64();
    if (now < nextAt) return;
    const bool first = !nextAt;
    nextAt = now + 1000;
    if (first) {
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        processors = si.dwNumberOfProcessors;
    }
    track(game, world::tickThread());
    track(render, stalls::renderThread());
    const unsigned long long tsc = __rdtsc(), ticks = world::ticks();
    const double elapsed = double(tsc - tscAt);
    tscAt = tsc;
    const auto s = frames::second();
    const std::string gameBusy = busy(game, elapsed);
    const std::string renderBusy = game.id == render.id ? "same thread" : busy(render, elapsed);
    const auto use = cpuUse();
    const auto mem = memory();
    const auto playerTicks = ticks - ticksAt;
    ticksAt = ticks;
    if (first) return;
    const double avg = s.frames ? s.ms / s.frames : 0.0;
    logger::info("second: {} frames, {:.2f} ms average, worst {:.1f} ms, {} over 7 ms, longest present call {:.1f} ms; "
                 "game thread {}, render thread {}, {} player ticks, {} popups and {} chat lines built; clock {:.0f} MHz; {}; {}",
                 s.frames, avg, s.worst, s.slow, s.present, gameBusy, renderBusy, playerTicks, uiboost::takeBuilt(), uiboost::takeChat(),
                 clockMhz(), use, mem);
}

void close() {
    for (auto* t : {&game, &render}) {
        if (t->handle) CloseHandle(t->handle);
        *t = Thread{};
    }
}

}
