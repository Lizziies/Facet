#include "UiWork.hpp"
#include "Memory.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "hook/Hook.hpp"
#include "sig/Sigs.hpp"

#include <windows.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <format>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

namespace uiwork {

namespace {

using Fn = unsigned long long (*)(unsigned long long, unsigned long long, unsigned long long, unsigned long long);

struct Target {
    const char* label;
    uintptr_t rva;
    unsigned char prologue[32];
    bool external = false;
};

// 1.26.65.1. Each takes at most four integer arguments and reads nothing from the caller's stack, so a timing
// detour can pass rcx, rdx, r8 and r9 through. The first 14 bytes are not compared, another client may have
// hooked one of them first.
// - FactoryComponent::create builds a control from a factory's control_ids ("FactoryComponent::create - {} was
//   not found in the control_ids"). Every server stall sample deep-copied property bags under a control build.
// - The UIScene update (this, bool, int) runs the data binding of every screen; most stall samples sit under it.
// - The HudScreenController (vtable +0xF1FF450): +0x4B5EB40 creates the hud title, item text and chat items,
//   +0x4B6F7D0 also creates chat items, +0x4B6F4D0 rebuilds the actionbar after a reset, +0x4B6EA20 handles the
//   hud events (this, type 10 to 45), and +0x4B6ED20 rebuilds the actionbar control from GuiData.
// - +0x888F600 creates the scoreboard sidebar sections (sidebar_section_factory).
// - +0x1919FB0 applies one data binding of a control (string_view name, UIControl&, its property list); the
//   binding update +0x1919B40 calls it once per binding with the name or its override, and collection bindings
//   (#collection_length and the like) create their items through FactoryComponent::create from here.
constexpr Target targets[] = {
    {"factory", 0x1916C90, {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0x78,
                            0x0E, 0x00, 0x00, 0x48, 0x8D, 0xAC, 0x24, 0x80, 0x00, 0x00, 0x00, 0x0F, 0x29, 0xBD, 0xE0, 0x0D}},
    {"scene update", 0x4CAB940, {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0x78,
                                 0x0D, 0x00, 0x00, 0x48, 0x8D, 0xAC, 0x24, 0x80, 0x00, 0x00, 0x00, 0x0F, 0x29, 0xB5, 0xE0, 0x0C}},
    {"hud items", 0x4B5EB40, {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0xC8,
                              0x03, 0x00, 0x00, 0x48, 0x8D, 0xAC, 0x24, 0x80, 0x00, 0x00, 0x00, 0x44, 0x0F, 0x29, 0x85, 0x30},
     true},
    {"hud chat", 0x4B6F7D0, {0x55, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0x08, 0x01, 0x00, 0x00, 0x48, 0x8D, 0xAC, 0x24, 0x80,
                             0x00, 0x00, 0x00, 0x48, 0xC7, 0x85, 0x80, 0x00, 0x00, 0x00, 0xFE, 0xFF, 0xFF, 0xFF, 0x48, 0x89}},
    {"hud reset", 0x4B6F4D0, {0x56, 0x48, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00, 0x48, 0x89, 0xCE, 0x48, 0xB8, 0x1B, 0x00, 0x1C,
                              0x00, 0x1D, 0x00, 0x1E, 0x00, 0x48, 0x89, 0x44, 0x24, 0x28, 0x48, 0x8B, 0x89, 0xF0, 0x0B, 0x00}},
    {"hud event", 0x4B6EA20, {0x55, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00, 0x48, 0x8D, 0xAC,
                              0x24, 0x80, 0x00, 0x00, 0x00, 0x48, 0xC7, 0x45, 0xF8, 0xFE, 0xFF, 0xFF, 0xFF, 0x89, 0xD6, 0x48}},
    {"actionbar", 0x4B6ED20, {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0x08,
                              0x01, 0x00, 0x00, 0x48, 0x8D, 0xAC, 0x24, 0x80, 0x00, 0x00, 0x00, 0x48, 0xC7, 0x85, 0x80, 0x00}},
    {"sidebar", 0x888F600, {0x55, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x60, 0x48, 0x8D, 0x6C, 0x24, 0x60, 0x48,
                            0xC7, 0x45, 0xF8, 0xFE, 0xFF, 0xFF, 0xFF, 0x31, 0xC0, 0x80, 0xB9, 0x2C, 0x01, 0x00, 0x00, 0x00}},
    {"binding", 0x1919FB0, {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0xB8,
                            0x09, 0x00, 0x00, 0x48, 0x8D, 0xAC, 0x24, 0x80, 0x00, 0x00, 0x00, 0x0F, 0x29, 0xB5, 0x20, 0x09}},
};
constexpr size_t targetCount = std::size(targets);
constexpr size_t hudItems = 2, hudEvent = 5, binding = 8;
constexpr int firstEvent = 10, lastEvent = 45;
constexpr size_t slotCount = targetCount + (lastEvent - firstEvent + 1);
constexpr size_t checkedFrom = 14;

std::array<Fn, targetCount> originals{};

struct Stat {
    std::atomic<unsigned> calls{0};
    std::atomic<long long> ticks{0}, worst{0};
};
std::array<Stat, slotCount> stats;

struct Recent {
    std::atomic<int> slot{-1}, name{-1};
    std::atomic<long long> start{0}, end{0};
};
std::array<Recent, 64> recent;
std::atomic<unsigned> nextRecent{0};

// Bindings that took a millisecond or more, by name. A name is only logged when the game exe has it as a string,
// so it is one of the game's own bindings; a name a resource pack made up is logged as a hash.
struct Named {
    unsigned long long hash = 0;
    char name[64]{};
    unsigned calls = 0;
    long long ticks = 0, worst = 0;
    int known = 0;
};
std::array<Named, 64> named;
size_t namedCount = 0;
std::mutex namedLock;

// Factory builds by caller and factory component, to see which element a server UI keeps rebuilding. A factory is
// logged by the order it was first seen in, not by its address.
struct Build {
    uintptr_t caller = 0, factory = 0;
    unsigned calls = 0, number = 0;
    long long ticks = 0;
};
std::array<Build, 48> builds;
size_t buildCount = 0;
unsigned factoriesSeen = 0;
std::mutex buildLock;

LARGE_INTEGER qpf{};
long long longTicks = 0, namedTicks = 0;
ULONGLONG minuteStart = 0;
bool active = false;

std::string label(size_t slot) {
    if (slot < targetCount) return targets[slot].label;
    return std::format("hud event {}", firstEvent + int(slot - targetCount));
}

size_t slotOf(size_t target, unsigned long long second) {
    if (target != hudEvent) return target;
    const int type = int(second);
    return type >= firstEvent && type <= lastEvent ? targetCount + size_t(type - firstEvent) : target;
}

int nameOf(unsigned long long view, long long t) {
    struct {
        uintptr_t data;
        size_t size;
    } sv{};
    if (!mem::read(uintptr_t(view), sv) || !sv.size || sv.size >= sizeof(Named::name)) return -1;
    char text[sizeof(Named::name)]{};
    if (!mem::readBytes(sv.data, text, sv.size)) return -1;
    unsigned long long hash = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < sv.size; ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c < 0x21 || c > 0x7e) return -1;
        hash = (hash ^ c) * 0x100000001b3ull;
    }
    std::scoped_lock g(namedLock);
    size_t i = 0;
    while (i < namedCount && named[i].hash != hash) ++i;
    if (i == namedCount) {
        if (namedCount == named.size()) return -1;
        named[i].hash = hash;
        std::copy(text, text + sv.size, named[i].name);
        ++namedCount;
    }
    auto& n = named[i];
    ++n.calls;
    n.ticks += t;
    n.worst = std::max(n.worst, t);
    return int(i);
}

void record(size_t slot, long long start, long long end, int name = -1) {
    auto& s = stats[slot];
    const long long t = end - start;
    s.calls.fetch_add(1, std::memory_order_relaxed);
    s.ticks.fetch_add(t, std::memory_order_relaxed);
    long long w = s.worst.load(std::memory_order_relaxed);
    while (t > w && !s.worst.compare_exchange_weak(w, t, std::memory_order_relaxed)) {
    }
    if (t < longTicks) return;
    auto& r = recent[nextRecent.fetch_add(1, std::memory_order_relaxed) % recent.size()];
    r.slot.store(-1, std::memory_order_relaxed);
    r.name.store(name, std::memory_order_relaxed);
    r.start.store(start, std::memory_order_relaxed);
    r.end.store(end, std::memory_order_relaxed);
    r.slot.store(int(slot), std::memory_order_release);
}

double ms(long long ticks) { return double(ticks) * 1000.0 / double(qpf.QuadPart); }

void noteBuild(uintptr_t caller, uintptr_t factory, long long t) {
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    caller -= base;
    std::scoped_lock g(buildLock);
    size_t i = 0;
    while (i < buildCount && (builds[i].caller != caller || builds[i].factory != factory)) ++i;
    if (i == buildCount) {
        if (buildCount == builds.size()) return;
        unsigned number = 0;
        for (size_t k = 0; k < buildCount && !number; ++k)
            if (builds[k].factory == factory) number = builds[k].number;
        builds[i] = Build{caller, factory, 0, number ? number : ++factoriesSeen, 0};
        ++buildCount;
    }
    ++builds[i].calls;
    builds[i].ticks += t;
}

#ifdef _MSC_VER
#define CALLER reinterpret_cast<uintptr_t>(_ReturnAddress())
#else
#define CALLER reinterpret_cast<uintptr_t>(__builtin_return_address(0))
#endif

template <size_t I>
unsigned long long timed(unsigned long long a, unsigned long long b, unsigned long long c, unsigned long long d) {
    hook::Active hold;
    const uintptr_t caller = CALLER;
    LARGE_INTEGER start, end;
    QueryPerformanceCounter(&start);
    const auto result = originals[I](a, b, c, d);
    QueryPerformanceCounter(&end);
    guard::call("ui timing", [&] {
        const long long t = end.QuadPart - start.QuadPart;
        // the view points into the control's binding list, which a rebuild can free, but mimalloc keeps the
        // pages mapped and the read is guarded
        const int name = I == binding && t >= namedTicks ? nameOf(a, t) : -1;
        record(slotOf(I, b), start.QuadPart, end.QuadPart, name);
        if (I == 0) noteBuild(caller, uintptr_t(a), t);
    });
    return result;
}

bool inExe(std::string_view name) {
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if ((sec->Characteristics & IMAGE_SCN_MEM_EXECUTE) || !(sec->Characteristics & IMAGE_SCN_MEM_READ)) continue;
        std::string_view all(reinterpret_cast<const char*>(base + sec->VirtualAddress), sec->Misc.VirtualSize);
        for (size_t at = all.find(name); at != std::string_view::npos; at = all.find(name, at + 1))
            if (at && !all[at - 1] && at + name.size() < all.size() && !all[at + name.size()]) return true;
    }
    return false;
}

// Facet's threads only; the exe is searched without the lock, so the game thread never waits for it
std::string shown(int index) {
    Named n;
    {
        std::scoped_lock g(namedLock);
        if (index < 0 || size_t(index) >= namedCount) return "binding ?";
        n = named[size_t(index)];
    }
    if (!n.known) {
        n.known = inExe(n.name) ? 1 : 2;
        std::scoped_lock g(namedLock);
        named[size_t(index)].known = n.known;
    }
    return n.known == 1 ? std::format("binding {}", n.name) : std::format("pack binding {:08x}", unsigned(n.hash));
}

bool matches(uintptr_t at, const Target& t) {
    unsigned char code[sizeof t.prologue];
    if (!mem::readBytes(at, code, sizeof code)) return false;
    return std::equal(code + checkedFrom, code + sizeof code, t.prologue + checkedFrom);
}

template <size_t... I>
int installAll(uintptr_t base, std::index_sequence<I...>) {
    int done = 0;
    auto one = [&](size_t i, Fn detour) {
        if (targets[i].external) return;
        const uintptr_t at = base + targets[i].rva;
        if (!matches(at, targets[i])) {
            logger::warn("ui timing: {} at +0x{:X} looks different, not timed", targets[i].label, targets[i].rva);
            return;
        }
        if (hook::install(targets[i].label, reinterpret_cast<void*>(at), detour, &originals[i])) ++done;
    };
    (one(I, &timed<I>), ...);
    return done;
}

}

void install() {
    const auto s = sigs::stats();
    if (s.game != "1.26.65") {
        logger::info("ui timing: only mapped for 1.26.65, the game is {}", s.game);
        return;
    }
    QueryPerformanceFrequency(&qpf);
    longTicks = qpf.QuadPart * 2 / 1000;
    namedTicks = qpf.QuadPart / 1000;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const int done = installAll(base, std::make_index_sequence<targetCount>{});
    active = done > 0;
    minuteStart = GetTickCount64();
    logger::info("ui timing: {} of {} game functions timed, the hud tick through ui boost", done, targetCount - 1);
}

void minute() {
    if (!active) return;
    const ULONGLONG now = GetTickCount64();
    if (now - minuteStart < 60000) return;
    minuteStart = now;
    std::string out;
    for (size_t i = 0; i < slotCount; ++i) {
        auto& s = stats[i];
        const unsigned calls = s.calls.exchange(0, std::memory_order_relaxed);
        const long long ticks = s.ticks.exchange(0, std::memory_order_relaxed);
        const long long worst = s.worst.exchange(0, std::memory_order_relaxed);
        if (!calls) continue;
        if (!out.empty()) out += "; ";
        out += std::format("{} {}x {:.0f} ms, worst {:.1f} ms", label(i), calls, ms(ticks), ms(worst));
    }
    logger::info("ui: {}", out.empty() ? std::string("no timed calls") : out);

    std::vector<std::pair<long long, int>> slow;
    {
        std::scoped_lock g(namedLock);
        for (size_t i = 0; i < namedCount; ++i)
            if (named[i].calls) slow.push_back({named[i].ticks, int(i)});
    }
    std::sort(slow.rbegin(), slow.rend());
    if (slow.size() > 8) slow.resize(8);
    out.clear();
    for (auto& [ticks, i] : slow) {
        const std::string name = shown(i);
        std::scoped_lock g(namedLock);
        auto& n = named[size_t(i)];
        if (!out.empty()) out += "; ";
        out += std::format("{} {}x {:.0f} ms, worst {:.1f} ms", name, n.calls, ms(n.ticks), ms(n.worst));
    }
    {
        std::scoped_lock g(namedLock);
        for (size_t i = 0; i < namedCount; ++i) named[i].calls = 0, named[i].ticks = named[i].worst = 0;
    }
    if (!out.empty()) logger::info("ui bindings over 1 ms: {}", out);

    std::vector<Build> top;
    {
        std::scoped_lock g(buildLock);
        for (size_t i = 0; i < buildCount; ++i)
            if (builds[i].calls) top.push_back(builds[i]);
        for (size_t i = 0; i < buildCount; ++i) builds[i].calls = 0, builds[i].ticks = 0;
    }
    std::sort(top.begin(), top.end(), [](auto& x, auto& y) { return x.ticks > y.ticks; });
    if (top.size() > 6) top.resize(6);
    out.clear();
    for (auto& b : top) {
        if (!out.empty()) out += "; ";
        out += std::format("factory {} from +0x{:X} {}x {:.0f} ms", b.number, b.caller, b.calls, ms(b.ticks));
    }
    if (!out.empty()) logger::info("ui builds: {}", out);
}

void hudTick(long long start, long long end) {
    if (!active) return;
    guard::call("ui timing", [&] { record(hudItems, start, end); });
}

// which hud texts came right before a stall, to tell what a pack's own build followed
constexpr const char* askNames[] = {"item_text_factory", "hud_title_text_factory", "hud_actionbar_text_factory",
                                    "chat_item_factory", "hud_tip_text_factory"};
constexpr const char* askLabels[] = {"popup", "title", "actionbar", "chat line", "tip"};
std::array<std::atomic<long long>, std::size(askNames)> lastAsk{};

void asked(const char* factory, long long at) {
    for (size_t i = 0; i < std::size(askNames); ++i)
        if (!std::strcmp(factory, askNames[i])) return lastAsk[i].store(at, std::memory_order_relaxed);
}

std::string asksAround(long long from, long long to) {
    if (!active) return {};
    std::string out;
    for (size_t i = 0; i < std::size(askNames); ++i) {
        const long long at = lastAsk[i].load(std::memory_order_relaxed);
        if (!at || at > to || ms(from - at) > 2000.0) continue;
        if (!out.empty()) out += ", ";
        out += std::format("{} {:+.0f} ms", askLabels[i], ms(at - from));
    }
    return out.empty() ? std::string("no hud text in the 2 s before") : "last hud texts " + out;
}

std::string during(long long from, long long to) {
    if (!active) return {};
    // per slot, and per name for bindings
    std::vector<std::pair<long long, std::pair<int, int>>> found;
    for (auto& r : recent) {
        const int slot = r.slot.load(std::memory_order_acquire);
        if (slot < 0 || size_t(slot) >= slotCount) continue;
        const int name = slot == int(binding) ? r.name.load(std::memory_order_relaxed) : -1;
        const long long start = r.start.load(std::memory_order_relaxed), end = r.end.load(std::memory_order_relaxed);
        if (end < from || start > to) continue;
        auto it = std::find_if(found.begin(), found.end(), [&](auto& f) { return f.second == std::pair(slot, name); });
        if (it == found.end()) found.push_back({end - start, {slot, name}});
        else it->first = std::max(it->first, end - start);
    }
    std::sort(found.rbegin(), found.rend());
    std::string out;
    for (auto& [ticks, key] : found) {
        if (!out.empty()) out += ", ";
        const std::string what = key.first == int(binding) && key.second >= 0 ? shown(key.second) : label(size_t(key.first));
        out += std::format("{} {:.0f} ms", what, ms(ticks));
    }
    return out.empty() ? std::string("none of the timed calls") : out;
}

}
