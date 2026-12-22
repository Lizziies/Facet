#include "Frames.hpp"
#include "Input.hpp"
#include "core/Cost.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "game/World.hpp"

#include <dxgi1_4.h>
#include <psapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <format>
#include <mutex>
#include <string>
#include <utility>

namespace frames {

namespace {

constexpr double slowMs = 12.0, hitchMs = 50.0;
constexpr size_t maxHitches = 4;

// One interval runs from a Present call to the next, so it holds the previous call itself (present) and everything
// the game did until it presented again.
struct Share {
    double ms = 0.0, facet = 0.0, present = 0.0;
    unsigned long long ticks = 0;
    DWORD faults = 0;
    unsigned videoMb = 0, budgetMb = 0;
    std::chrono::system_clock::time_point end{};
};

struct Minute {
    double fps = 0.0, overlayAvg = 0.0, overlayWorst = 0.0, p99 = 0.0, facetPerFrame = 0.0, facetMost = 0.0, presentMost = 0.0;
    double presentMs = 0.0;
    unsigned slow = 0, intervals = 0, hitchCount = 0, presents = 0, unsynced = 0, askedSync = 0, tearing = 0;
    double inputMs = 0.0, inputP99 = 0.0, handedMs = 0.0, handedP99 = 0.0;
    unsigned inputFrames = 0, reads = 0;
    Share worst;
    std::array<Share, maxHitches> hitches{};
    size_t kept = 0;
};

LARGE_INTEGER qpf{};
LARGE_INTEGER since{}, previous{};
unsigned long long facetAt = 0, facetSince = 0, ticksAt = 0;
DWORD faultsAt = 0;
unsigned frameCount = 0, lastMode = ~0u, modeLines = 0;
double overlayTotal = 0.0, lastPresent = 0.0;
Minute cur;
Summary completed;
using Histogram = std::array<unsigned, 201>;
Histogram histogram{}, inputHistogram{}, handedHistogram{};
// the mouse reading the frame being presented can show, until the Present call returns
long long frameRead = 0;

std::mutex lock;
Minute ready;
bool pending = false;

// handed over every 100 ms so the render thread takes the lock about ten times a second
constexpr double secondSlowMs = 7.0;
Second secCur, secReady;
long long secHanded = 0;

// Video memory is sampled once a second on Facet's own thread. A process past its local budget gets resources moved
// to system memory by the OS, which shows up as stalls.
struct Memory {
    unsigned long long videoPeak = 0, budgetLow = 0, sharedPeak = 0, working = 0, privateBytes = 0;
    unsigned samples = 0, overBudget = 0;
};
std::mutex adapterLock;
IDXGIAdapter3* adapter = nullptr;
std::atomic<unsigned> videoNow{0}, budgetNow{0}, presents{0};
// the newest mouse reading and how many came since the last Present
std::atomic<long long> readAt{0};
std::atomic<unsigned> reads{0};
// render thread writes, the menu reads
std::atomic<float> liveUnsynced{0.f}, liveAsked{0.f};

void smooth(std::atomic<float>& v, float sample) {
    float was = v.load(std::memory_order_relaxed);
    v.store(was + (sample - was) * 0.02f, std::memory_order_relaxed);
}
Memory mem;
DWORD minuteFaultsAt = 0;
ULONGLONG sampledAt = 0;

double ms(unsigned long long ticks) { return double(ticks) * 1000.0 / double(qpf.QuadPart); }
unsigned mb(unsigned long long bytes) { return unsigned(bytes >> 20); }

DWORD pageFaults() {
    PROCESS_MEMORY_COUNTERS c{};
    return GetProcessMemoryInfo(GetCurrentProcess(), &c, sizeof c) ? c.PageFaultCount : 0;
}

void sample() {
    {
        std::scoped_lock g(adapterLock);
        DXGI_QUERY_VIDEO_MEMORY_INFO local{}, shared{};
        if (adapter && SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local)) &&
            SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &shared))) {
            mem.videoPeak = std::max(mem.videoPeak, local.CurrentUsage);
            mem.budgetLow = mem.samples ? std::min(mem.budgetLow, local.Budget) : local.Budget;
            mem.sharedPeak = std::max(mem.sharedPeak, shared.CurrentUsage);
            if (local.CurrentUsage > local.Budget) ++mem.overBudget;
            ++mem.samples;
            videoNow.store(mb(local.CurrentUsage), std::memory_order_relaxed);
            budgetNow.store(mb(local.Budget), std::memory_order_relaxed);
        }
    }
    PROCESS_MEMORY_COUNTERS_EX c{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c), sizeof c)) return;
    mem.working = c.WorkingSetSize;
    mem.privateBytes = c.PrivateUsage;
}

void logMemory() {
    const DWORD faults = pageFaults();
    const DWORD faultsThisMinute = minuteFaultsAt ? faults - minuteFaultsAt : 0;
    minuteFaultsAt = faults;
    std::string video = "video memory not readable";
    if (mem.samples)
        video = std::format("video {} MB at most of a budget of at least {} MB, over budget {}/{} s, shared {} MB",
                            mb(mem.videoPeak), mb(mem.budgetLow), mem.overBudget, mem.samples, mb(mem.sharedPeak));
    logger::info("memory: {}; working set {} MB, private {} MB, {} page faults", video, mb(mem.working),
                 mb(mem.privateBytes), faultsThisMinute);
    mem = Memory{};
}

void reset(LARGE_INTEGER at) {
    since = at;
    frameCount = 0;
    overlayTotal = 0.0;
    cur = Minute{};
    histogram.fill(0);
    inputHistogram.fill(0);
    handedHistogram.fill(0);
    facetSince = guard::spentTicks();
}

// half-millisecond buckets, the last one for 100 ms and more
void bucket(Histogram& h, double ms) { ++h[size_t(std::min(ms * 2.0, 200.0))]; }

double percentile99(const Histogram& h, unsigned total) {
    const unsigned rank = total - total / 100;
    unsigned cumulative = 0;
    for (size_t i = 0; rank && i < h.size(); ++i) {
        cumulative += h[i];
        if (cumulative >= rank) return i == h.size() - 1 ? 100.0 : (double(i) + 1.0) * 0.5;
    }
    return 0.0;
}

// The latest mouse reading before a Present is the newest input that frame can show. Only frames while the game
// holds the mouse count: on its own screens and in the menu the camera does not follow the mouse.
void inputLag(LARGE_INTEGER start) {
    frameRead = 0;
    const unsigned n = reads.exchange(0, std::memory_order_acquire);
    if (!n || !input::gameMouse()) return;
    const long long at = readAt.load(std::memory_order_relaxed);
    if (!at || start.QuadPart < at) return;
    frameRead = at;
    const double lag = ms(start.QuadPart - at);
    bucket(inputHistogram, lag);
    ++cur.inputFrames;
    cur.inputMs += lag;
    cur.reads += n;
}

// Everything between the game's last mouse reading and the return of the Present call (Facet's overlay, a main
// client's drawing and its waits, the swapchain taking the frame) is time the frame waits before it can be shown.
void handedOver() {
    if (!frameRead) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const double lag = ms(now.QuadPart - std::exchange(frameRead, 0));
    bucket(handedHistogram, lag);
    cur.handedMs += lag;
}

// A long interval while the game is not in front is the game resting, not a hitch.
void interval(const Share& s, HWND window) {
    bucket(histogram, s.ms);
    ++cur.intervals;
    if (s.ms > slowMs) ++cur.slow;
    cur.facetMost = std::max(cur.facetMost, s.facet);
    cur.presentMost = std::max(cur.presentMost, s.present);
    if (s.ms > cur.worst.ms) cur.worst = s;
    ++secCur.frames;
    secCur.ms += s.ms;
    secCur.worst = std::max(secCur.worst, s.ms);
    secCur.present = std::max(secCur.present, s.present);
    if (s.ms > secondSlowMs) ++secCur.slow;
    if (s.ms < hitchMs || (window && GetForegroundWindow() != window)) return;
    ++cur.hitchCount;
    if (cur.kept == maxHitches) return;
    cur.hitches[cur.kept] = s;
    cur.hitches[cur.kept++].end = std::chrono::system_clock::now();
}

}

Summary summary() { return completed; }

void restart() {
    completed = {};
    previous = {};
    since = {};
    lastPresent = 0.0;
}

void presented(double ms, UINT asked, UINT sync, UINT flags) {
    handedOver();
    lastPresent = ms;
    ++cur.presents;
    cur.presentMs += ms;
    if (!sync) ++cur.unsynced;
    if (asked) ++cur.askedSync;
    smooth(liveUnsynced, sync ? 0.f : 1.f);
    smooth(liveAsked, asked ? 1.f : 0.f);
    if (flags & DXGI_PRESENT_ALLOW_TEARING) ++cur.tearing;
    const unsigned mode = (asked & 0xff) << 24 | (sync & 0xff) << 16 | (flags & 0xffff);
    if (mode == lastMode || modeLines >= 8) return;
    lastMode = mode;
    ++modeLines;
    logger::info("present mode: sync interval {} (the game asked for {}), tearing {}, flags 0x{:X}", sync, asked,
                 flags & DXGI_PRESENT_ALLOW_TEARING ? "allowed" : "off", flags);
}

void mouseRead() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    readAt.store(now.QuadPart, std::memory_order_relaxed);
    reads.fetch_add(1, std::memory_order_release);
}

void watch(IDXGIAdapter3* next) {
    if (next) next->AddRef();
    IDXGIAdapter3* old = nullptr;
    {
        std::scoped_lock g(adapterLock);
        old = std::exchange(adapter, next);
    }
    if (old) old->Release();
}

void present(LARGE_INTEGER start, double overlayMs, HWND window) {
    if (!qpf.QuadPart) QueryPerformanceFrequency(&qpf);
    const unsigned long long facet = guard::spentTicks(), ticks = world::ticks();
    // a system call on every Present, so only playtest builds count page faults per hitch
#ifdef FACET_PLAYTEST
    const DWORD faults = pageFaults();
#else
    const DWORD faults = 0;
#endif
    if (!since.QuadPart) reset(start);
    if (previous.QuadPart && start.QuadPart >= previous.QuadPart)
        interval({ms(start.QuadPart - previous.QuadPart), ms(facet - facetAt), lastPresent, ticks - ticksAt, faults - faultsAt,
                  videoNow.load(std::memory_order_relaxed), budgetNow.load(std::memory_order_relaxed)},
                 window);
    inputLag(start);
    if (start.QuadPart - secHanded >= qpf.QuadPart / 10) {
        secHanded = start.QuadPart;
        std::scoped_lock g(lock);
        secReady.frames += secCur.frames;
        secReady.slow += secCur.slow;
        secReady.ms += secCur.ms;
        secReady.worst = std::max(secReady.worst, secCur.worst);
        secReady.present = std::max(secReady.present, secCur.present);
        secCur = Second{};
    }
    previous = start;
    facetAt = facet;
    ticksAt = ticks;
    faultsAt = faults;
    ++frameCount;
    presents.fetch_add(1, std::memory_order_relaxed);
    overlayTotal += overlayMs;
    cur.overlayWorst = std::max(cur.overlayWorst, overlayMs);
    const double seconds = double(start.QuadPart - since.QuadPart) / double(qpf.QuadPart);
    if (seconds < 60.0) return;
    cur.fps = frameCount / seconds;
    cur.overlayAvg = overlayTotal / frameCount;
    cur.facetPerFrame = ms(facet - facetSince) / frameCount;
    cur.p99 = percentile99(histogram, cur.intervals);
    cur.inputP99 = percentile99(inputHistogram, cur.inputFrames);
    cur.handedP99 = percentile99(handedHistogram, cur.inputFrames);
    completed = {cur.intervals, cur.slow, cur.inputFrames, cur.fps, cur.p99,
                 cur.inputFrames ? cur.inputMs / cur.inputFrames : 0.,
                 cur.inputFrames ? cur.handedMs / cur.inputFrames : 0.};
    {
        std::scoped_lock g(lock);
        ready = cur;
        pending = true;
    }
    reset(start);
}

Second second() {
    std::scoped_lock g(lock);
    return std::exchange(secReady, Second{});
}

unsigned videoMb() { return videoNow.load(std::memory_order_relaxed); }

void flushLog() {
    const ULONGLONG now = GetTickCount64();
    if (now - sampledAt >= 1000) {
        sampledAt = now;
        sample();
    }
    Minute m;
    {
        std::scoped_lock g(lock);
        if (!pending) return;
        pending = false;
        m = ready;
    }
    logger::info("frames: {:.0f} fps, overlay {:.2f} ms average, {:.2f} ms worst; present interval p99 bucket {:.1f} ms "
                 "(100 ms capped), worst {:.2f} ms, >12 ms: {}/{}; facet {:.3f} ms per frame, at most {:.2f} ms in one "
                 "interval; present call {:.2f} ms average, {:.1f} ms at most; sync interval 0 on {}/{} presents (the game asked "
                 "for vsync on {}), tearing allowed on {}",
                 m.fps, m.overlayAvg, m.overlayWorst, m.p99, m.worst.ms, m.slow, m.intervals, m.facetPerFrame, m.facetMost,
                 m.presents ? m.presentMs / m.presents : 0.0, m.presentMost, m.unsynced, m.presents, m.askedSync, m.tearing);
    if (m.inputFrames)
        logger::info("input: mouse read to present avg {:.2f} ms, p99 {:.1f} ms; to the frame handed over avg {:.2f} ms, p99 {:.1f} ms; "
                     "{:.1f} reads per frame over {} frames",
                     m.inputMs / m.inputFrames, m.inputP99, m.handedMs / m.inputFrames, m.handedP99,
                     double(m.reads) / m.inputFrames, m.inputFrames);
    cost::flush(unsigned(m.intervals));
    logMemory();
    for (size_t i = 0; i < m.kept; i++) {
        const Share& h = m.hitches[i];
        const auto end = std::chrono::floor<std::chrono::milliseconds>(h.end);
#ifdef FACET_PLAYTEST
        logger::info("hitch {:.1f} ms until {:%H:%M:%S}: present call {:.1f} ms, facet {:.2f} ms, {} player ticks, {} page faults, video {} of {} MB",
                     h.ms, end, h.present, h.facet, h.ticks, h.faults, h.videoMb, h.budgetMb);
#else
        logger::info("hitch {:.1f} ms until {:%H:%M:%S}: present call {:.1f} ms, facet {:.2f} ms, {} player ticks, video {} of {} MB",
                     h.ms, end, h.present, h.facet, h.ticks, h.videoMb, h.budgetMb);
#endif
    }
    if (m.hitchCount > m.kept) logger::info("{} more hitches over {:.0f} ms this minute", m.hitchCount - m.kept, hitchMs);
}

unsigned count() { return presents.load(std::memory_order_relaxed); }

Live live() {
    return {liveUnsynced.load(std::memory_order_relaxed), liveAsked.load(std::memory_order_relaxed)};
}

}
