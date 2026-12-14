#include "Options.hpp"
#include "Memory.hpp"
#include "World.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "sig/Scanner.hpp"
#include "sig/Sigs.hpp"

#include <windows.h>

#include <atomic>
#include <vector>

namespace gameopts {

namespace {

// 1.26.65: ClientInstance slot 173 (+0x568) returns the Options it points to at +0x90. Options slot 27 (+0xd8)
// is getOption(OptionID), returning a shared_ptr through rdx. Option+8 is its observer; observer+0x238 points at an
// option that overrides this one, so the value the game uses is at the end of that chain, and Option::canModify
// (+0x9C0FA0) is false for an overridden option or when the observer's check (+0x180) says no.
// Improved input response is OptionID 0x2f1, a BoolOption (table +0xF0A01C0, value byte at +0x10, set through
// BoolOption::set +0x9C3060: option, value, save). VSync is OptionID 0x34, a subclass of IntOption (table
// +0xF0A0250, IntOption's own is +0xF0A0220; value int at +0x18, set through IntOption::set +0x9BF7E0: option,
// value, save, which clamps to its allowed values);
// its listener (+0x922C30) mirrors it to [+0x128C21F0]+0x30, which the renderer reads. The game does not use
// improved input response while its own VSync is off (its settings say so and grey the switch out), and test26 could
// not switch it off any more once VSync was off, so VSync is turned on before it and off after it. The listener of
// 0x2f1 (+0x8419C0) builds or drops the service behind it, registered in a ServiceLocator whose handle sits at
// +0x128D84F0.
using GetFn = void* (*)(uintptr_t options, uintptr_t* out, int id);
using SetBool = void (*)(uintptr_t option, bool value, bool save);
using SetInt = void (*)(uintptr_t option, int value, bool save);
using CanFn = bool (*)(uintptr_t option);

struct Option {
    const char* name;
    bool integer;
    int id = -1;
    uintptr_t table = 0;
    int value = -1;
    uintptr_t at = 0;
    std::atomic<int> wanted{-1};
    std::atomic<int> shown{-1};
    int seen = -1, tried = -1, logged = -2;
    bool odd = false;
    // Facet turned it on in this tick
    bool switchedOn = false;
};

uintptr_t base = 0;
SetBool setBool = nullptr;
SetInt setInt = nullptr;
CanFn canModify = nullptr;
std::vector<scanner::Region> code;
bool ready = false;
int clientSlot = -1, getSlot = -1, observer = -1, override_ = -1;
uintptr_t service = 0;

std::atomic<uintptr_t> client{0};
std::atomic<bool> runningNow{false};
Option vsync{"vsync", true}, response{"input response", false};
int loggedRunning = -1;
unsigned ticks = 0;

bool inGame(uintptr_t fn) {
    for (auto& r : code)
        if (fn >= r.start && fn < r.start + r.size) return true;
    return false;
}

uintptr_t slot(uintptr_t object, int index) {
    uintptr_t table = mem::pointer(object);
    uintptr_t fn = table ? mem::pointer(table + uintptr_t(index) * 8) : 0;
    return inGame(fn) ? fn : 0;
}

void release(uintptr_t counter) {
    if (!counter) return;
    // the Options object keeps its own reference, so this never drops the last one
    InterlockedDecrement(reinterpret_cast<volatile LONG*>(counter + 8));
}

uintptr_t find(Option& o) {
    if (o.odd) return 0;
    uintptr_t c = client.load(std::memory_order_relaxed);
    uintptr_t getOptions = c ? slot(c, clientSlot) : 0;
    if (!getOptions) return 0;
    uintptr_t options = reinterpret_cast<uintptr_t (*)(uintptr_t)>(getOptions)(c);
    uintptr_t get = options ? slot(options, getSlot) : 0;
    if (!get) return 0;
    uintptr_t out[2]{};
    reinterpret_cast<GetFn>(get)(options, out, o.id);
    release(out[1]);
    if (!out[0]) return 0;
    if (mem::pointer(out[0]) == o.table) return out[0];
    if (!o.odd)
        logger::warn("{}: option {} has another type than expected (table +0x{:X}), left alone", o.name, o.id,
                     mem::pointer(out[0]) - base);
    o.odd = true;
    return 0;
}

// the option whose value counts: this one, or the one overriding it
uintptr_t effective(uintptr_t o) {
    for (int depth = 0; o && depth < 8; depth++) {
        uintptr_t next = mem::pointer(mem::pointer(o + observer) + override_);
        if (!next) return o;
        o = next;
    }
    return o;
}

int read(const Option& o) {
    uintptr_t at = effective(o.at) + uintptr_t(o.value);
    if (o.integer) {
        int32_t v = 0;
        return mem::read(at, v) && v >= 0 ? (v > 0 ? 1 : 0) : -1;
    }
    uint8_t v = 0;
    return mem::read(at, v) && v <= 1 ? v : -1;
}

void write(const Option& o, int want) {
    if (o.integer) setInt(o.at, want, false);
    else setBool(o.at, want == 1, false);
}

// one attempt per wish: an option the game refuses to change (an override, a failed check) is left alone
bool apply(Option& o) {
    o.switchedOn = false;
    if (o.at && mem::pointer(o.at) != o.table) o.at = 0;
    if (!o.at) o.at = find(o);
    if (!o.at) return false;
    int want = o.wanted.load(std::memory_order_relaxed);
    if (want != o.seen) {
        o.seen = want;
        o.tried = -1;
    }
    if (want >= 0 && o.tried != want) {
        o.tried = want;
        if (read(o) != want) {
            if (canModify(o.at)) write(o, want);
            int now = read(o);
            o.switchedOn = now == 1 && want == 1;
            if (now == want) logger::info("{}: set {} in the running game", o.name, want ? "on" : "off");
            else logger::warn("{}: the game keeps it {}", o.name, now ? "on" : "off");
        }
    }
    int now = read(o);
    o.shown.store(now, std::memory_order_relaxed);
    if (now != o.logged) {
        o.logged = now;
        logger::info("{}: option {} in the game", o.name, now);
    }
    return true;
}

bool pending(const Option& o) {
    int want = o.wanted.load(std::memory_order_relaxed);
    return want >= 0 && want != o.tried;
}

void tick(uintptr_t) {
    if (++ticks % 20 && !pending(vsync) && !pending(response)) return;
    // the game only lets improved input response change while its VSync is on, so VSync goes on first and off last
    const bool vsyncLast = vsync.wanted.load(std::memory_order_relaxed) == 0;
    if (!vsyncLast) apply(vsync);
    const bool found = apply(response);
    if (vsyncLast) apply(vsync);
    if (!found) return;
    // the option was already on while the game's VSync was off: switched off and on again, as the player would in
    // the settings, so the game sets it up again with VSync on
    if (vsync.switchedOn && response.shown.load(std::memory_order_relaxed) == 1 && canModify(response.at)) {
        setBool(response.at, false, false);
        setBool(response.at, true, false);
        logger::info("input response: started again now that vsync is on");
    }
    bool running = mem::pointer(base + service) != 0;
    runningNow.store(running, std::memory_order_relaxed);
    if (int(running) == loggedRunning) return;
    loggedRunning = running;
    logger::info("input response: service {}", running ? "running" : "not running");
}

}

void init() {
    auto s = sigs::stats();
    if (s.game.empty()) return;
    if (s.game != s.matched) {
        logger::info("input response: no signatures for exactly this version, the switch takes effect after a restart");
        return;
    }
    base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    setBool = reinterpret_cast<SetBool>(sigs::address("BoolOption::set"));
    setInt = reinterpret_cast<SetInt>(sigs::address("IntOption::set"));
    canModify = reinterpret_cast<CanFn>(sigs::address("Option::canModify"));
    clientSlot = sigs::offset("client.getOptions");
    getSlot = sigs::offset("options.getOption");
    vsync.id = sigs::offset("option.vsync");
    vsync.value = sigs::offset("intOption.value");
    response.id = sigs::offset("option.inputResponse");
    response.value = sigs::offset("boolOption.value");
    observer = sigs::offset("option.observer");
    override_ = sigs::offset("observer.override");
    int vsyncTable = sigs::offset("rva.vsyncOption"), bools = sigs::offset("rva.boolOption");
    int locator = sigs::offset("rva.inputResponseService");
    if (!setBool || !setInt || !canModify || clientSlot < 0 || getSlot < 0 || vsync.id < 0 || vsync.value < 0 ||
        response.id < 0 || response.value < 0 || observer < 0 || override_ < 0 || vsyncTable < 0 || bools < 0 ||
        locator < 0) {
        logger::warn("input response: option offsets not found, the switch only takes effect after a restart");
        return;
    }
    vsync.table = base + uintptr_t(vsyncTable);
    response.table = base + uintptr_t(bools);
    service = uintptr_t(locator);
    code = scanner::codeRegions(base);
    ready = world::hooked();
    if (!ready) return;
    world::onTick(tick);
    logger::info("input response: live switch ready");
}

void seeClient(uintptr_t c) {
    if (ready && client.load(std::memory_order_relaxed) != c) client.store(c, std::memory_order_relaxed);
}

void want(bool gameVsync, bool inputResponse) {
    vsync.wanted.store(gameVsync ? 1 : 0, std::memory_order_relaxed);
    response.wanted.store(inputResponse ? 1 : 0, std::memory_order_relaxed);
}

State inputResponse() {
    return {response.shown.load(std::memory_order_relaxed), vsync.shown.load(std::memory_order_relaxed),
            runningNow.load(std::memory_order_relaxed)};
}

bool available() { return ready; }

}
