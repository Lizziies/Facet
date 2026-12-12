#include "UiBoost.hpp"
#include "core/Guard.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Memory.hpp"
#ifdef FACET_PLAYTEST
#include "game/UiWork.hpp"
#endif
#include "hook/Frames.hpp"
#include "hook/Hook.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <deque>
#include <format>
#include <string>

namespace {

// 1.26.65: every view binding of a new control registers a property change notification on its source control's
// property bag through +0x1C53E60 (bag, source property, target property, weak_ptr<UIControl>, std::function by
// value). The callee clones the function into a local notification, clones that into the bag's vector, calls the
// local once with the current value and destroys both the local and the argument. The function holds a closure
// with the binding's parsed expression, a vector of tokens with Json values, so every clone and destroy deep-copies
// or frees it. Server packs with many view bindings spend most of an element build there.
//
// MSVC's std::function is 64 bytes with its impl pointer in the last slot; an impl inside the object is stored
// inline, anything else on the heap. The impl table is copy(where), move(where), call(args...), target_type,
// delete_this(dealloc), get. The callee only ever clones the argument once and the local once (also on the paths
// that grow the vector or add a map node), and it frees the argument itself.
//
// So a heap impl in the argument is wrapped: its copy hands a second wrapper to the local, whose copy hands the
// original closure to the bag's vector. The local's single call is forwarded to that closure, and both wrappers are
// freed by the callee before it returns, so none outlives the hooked call. Two deep copies and two deep frees fewer
// per registration, the same closure in the vector, the same calls.
constexpr uintptr_t implSlot = 0x38;

using Copy = uintptr_t (*)(uintptr_t self, uintptr_t where);
using Call = uintptr_t (*)(uintptr_t self, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d);
using Plain = uintptr_t (*)(uintptr_t self);
using Delete = void (*)(uintptr_t self, bool dealloc);

uintptr_t slot(uintptr_t impl, int i) { return reinterpret_cast<const uintptr_t*>(*reinterpret_cast<const uintptr_t*>(impl))[i]; }

struct Wrapper {
    const void* const* table;
    uintptr_t closure;
    bool owns;
    bool hands;
};

std::atomic<unsigned> wrapped{0};
bool wrappedOnce = false;

uintptr_t copy(Wrapper* w, uintptr_t where);
uintptr_t call(Wrapper* w, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d);
uintptr_t targetType(Wrapper* w);
void destroy(Wrapper* w, bool);
uintptr_t get(Wrapper* w);

const void* const wrapperTable[] = {reinterpret_cast<const void*>(copy),    reinterpret_cast<const void*>(copy),
                                    reinterpret_cast<const void*>(call),    reinterpret_cast<const void*>(targetType),
                                    reinterpret_cast<const void*>(destroy), reinterpret_cast<const void*>(get)};

// The first copy of the argument's wrapper makes the local's wrapper, the first copy of that one hands the
// closure over; a wrapper that no longer owns it copies the closure the normal way.
uintptr_t copy(Wrapper* w, uintptr_t where) {
    if (!w->owns) return reinterpret_cast<Copy>(slot(w->closure, 0))(w->closure, where);
    w->owns = false;
    if (w->hands) return w->closure;
    return reinterpret_cast<uintptr_t>(new Wrapper{wrapperTable, w->closure, true, true});
}

uintptr_t call(Wrapper* w, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    return reinterpret_cast<Call>(slot(w->closure, 2))(w->closure, a, b, c, d);
}

uintptr_t targetType(Wrapper* w) { return reinterpret_cast<Plain>(slot(w->closure, 3))(w->closure); }

void destroy(Wrapper* w, bool) {
    if (w->owns) reinterpret_cast<Delete>(slot(w->closure, 4))(w->closure, true);
    delete w;
}

uintptr_t get(Wrapper* w) { return reinterpret_cast<Plain>(slot(w->closure, 5))(w->closure); }

using RegisterFn = uintptr_t (*)(uintptr_t bag, uintptr_t source, uintptr_t target, uintptr_t control, uintptr_t fn);
RegisterFn original = nullptr;
bool installed = false;
UiBoost* self = nullptr;
uintptr_t imageStart = 0, imageEnd = 0;
ULONGLONG nextLog = 0;

bool inImage(uintptr_t a) { return a >= imageStart && a < imageEnd; }

// Only a heap impl whose table lies in the game's image is wrapped; an inline one or anything unexpected goes
// through untouched.
void wrap(uintptr_t fn) {
    uintptr_t impl = 0, table0 = 0;
    if (!fn || !mem::read(fn + implSlot, impl) || !impl || impl == fn) return;
    if (!mem::read(impl, table0) || !inImage(table0)) return;
    uintptr_t first = 0;
    if (!mem::read(table0, first) || !inImage(first)) return;
    auto* w = new Wrapper{wrapperTable, impl, true, false};
    *reinterpret_cast<uintptr_t*>(fn + implSlot) = reinterpret_cast<uintptr_t>(w);
    wrapped.fetch_add(1, std::memory_order_relaxed);
    if (!wrappedOnce) {
        wrappedOnce = true;
        logger::info("ui boost: first view binding set up with fewer copies");
    }
}

// 1.26.65: a screen controller asks its scene for factory builds through a std::function the scene hands it in
// +0x4CC82F0. Its call (+0x4CFF250: closure, const std::string& factory name, data bag&) builds a control in every
// factory of the scene that carries the name. The hud tick asks for "item_text_factory" once for every popup text
// (the TextPacket popup and jukebox popup, the sleeping and locked item notices) and for "hud_tip_text_factory"
// once for every tip. A server pack that hangs heavy elements on those factories turns each popup into a dropped
// frame: in 0.3.8-test11 the frames over 12 ms per minute matched one group of four factories built together, one
// to one, 37 to 154 a minute. The bag holds a Json object at +8 with the control id, the text and, for popups,
// $wait_duration (0.04 s per character).
//
// Json::Value is 16 bytes: the payload, then the type byte (0 null, 1 int, 2 uint, 3 real, 4 string, 5 bool,
// 6 array, 7 object). A string's payload points at its char pointer; an object's at a std::map whose head node it
// holds first. Map nodes are MSVC's: left +0, parent +8, right +0x10, nil flag +0x19, the key's char pointer at
// +0x20 and the value at +0x28.
using RequestFn = void (*)(uintptr_t closure, uintptr_t name, uintptr_t data);
RequestFn originalRequest = nullptr;
bool requestsHooked = false;

constexpr ULONGLONG maxHold = 1500;

enum Kind { popup, tip, other };

struct Last {
    uintptr_t scene = 0;
    unsigned long long hash = 0;
    ULONGLONG at = 0, hold = 0;
};
std::array<Last, 2> last{};

struct Count {
    unsigned built = 0, repeats = 0, hidden = 0;
};
std::array<Count, 2> counts{};
std::atomic<unsigned> builtThisSecond{0};

// chat lines, see addChat below
struct ChatCount {
    unsigned built = 0, paced = 0, kept = 0, dropped = 0, atOnce = 0;
    ULONGLONG longestWait = 0;
} chat;
std::atomic<unsigned> chatThisSecond{0};

#ifdef FACET_PLAYTEST
struct Requested {
    unsigned long long hash = 0;
    char name[40]{};
    unsigned calls = 0;
    long long ticks = 0;
};
std::array<Requested, 16> requested{};
size_t requestedCount = 0;
LARGE_INTEGER qpf{};
#endif

struct JsonHash {
    unsigned long long h = 0xcbf29ce484222325ull;
    int nodes = 0;
    double wait = 0.0;
    bool ok = true;

    void mix(const void* p, size_t n) {
        auto* b = static_cast<const unsigned char*>(p);
        for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 0x100000001b3ull;
    }

    // reads a C string in pieces, so a short one near the end of a page is never read past
    bool text(uintptr_t at, char* keep = nullptr, size_t keepSize = 0) {
        size_t done = 0;
        for (int piece = 0; piece < 64; ++piece) {
            char chunk[16];
            const size_t room = 16 - (at & 15);
            if (!mem::readBytes(at, chunk, room)) return ok = false;
            for (size_t i = 0; i < room; ++i, ++done) {
                if (keep && done + 1 < keepSize) keep[done] = chunk[i];
                if (!chunk[i]) {
                    const char end = 0;
                    mix(&end, 1);
                    return true;
                }
                mix(&chunk[i], 1);
            }
            at += room;
        }
        return ok = false;
    }

    void value(uintptr_t v, int depth) {
        if (!ok || ++nodes > 512 || depth > 8) {
            ok = false;
            return;
        }
        uintptr_t payload = 0;
        signed char type = 0;
        if (!mem::read(v, payload) || !mem::read(v + 8, type)) {
            ok = false;
            return;
        }
        mix(&type, 1);
        switch (type) {
        case 0:
            return;
        case 1:
        case 2:
        case 3:
            mix(&payload, 8);
            return;
        case 5: {
            const unsigned char b = payload & 0xff;
            mix(&b, 1);
            return;
        }
        case 4: {
            uintptr_t chars = 0;
            if (payload && mem::read(payload, chars) && chars) text(chars);
            return;
        }
        case 7:
            object(payload, depth);
            return;
        default:
            ok = false;
        }
    }

    static bool nil(uintptr_t node) {
        unsigned char flag = 1;
        return !mem::read(node + 0x19, flag) || flag;
    }

    void object(uintptr_t map, int depth) {
        uintptr_t head = 0, node = 0;
        if (!map || !mem::read(map, head) || !head || !mem::read(head, node)) {
            ok = false;
            return;
        }
        // in order from the leftmost node, so the same keys and values always hash the same
        while (ok && node && node != head && !nil(node)) {
            if (++nodes > 512) {
                ok = false;
                return;
            }
            uintptr_t key = 0;
            char name[24]{};
            if (!mem::read(node + 0x20, key) || !key || !text(key, name, sizeof(name))) {
                ok = false;
                return;
            }
            value(node + 0x28, depth + 1);
            if (!std::strcmp(name, "$wait_duration")) {
                signed char type = 0;
                double seconds = 0.0;
                if (mem::read(node + 0x28 + 8, type) && type == 3 && mem::read(node + 0x28, seconds)) wait = seconds;
            }
            uintptr_t right = 0;
            if (!mem::read(node + 0x10, right)) {
                ok = false;
                return;
            }
            if (!nil(right)) {
                node = right;
                uintptr_t left = 0;
                while (mem::read(node, left) && !nil(left)) node = left;
                continue;
            }
            uintptr_t parent = 0;
            if (!mem::read(node + 8, parent)) {
                ok = false;
                return;
            }
            uintptr_t parentRight = 0;
            while (!nil(parent) && mem::read(parent + 0x10, parentRight) && parentRight == node) {
                node = parent;
                if (!mem::read(node + 8, parent)) {
                    ok = false;
                    return;
                }
            }
            node = parent;
        }
    }
};

// MSVC's std::string: inline buffer or pointer, size at +0x10, capacity at +0x18
bool nameOf(uintptr_t s, char (&out)[40]) {
    size_t size = 0, cap = 0;
    if (!mem::read(s + 0x10, size) || !mem::read(s + 0x18, cap) || !size || size >= sizeof(out)) return false;
    uintptr_t chars = s;
    if (cap >= 16 && !mem::read(s, chars)) return false;
    if (!mem::readBytes(chars, out, size)) return false;
    out[size] = 0;
    return true;
}

Kind kindOf(const char* name) {
    if (!std::strcmp(name, "item_text_factory")) return popup;
    if (!std::strcmp(name, "hud_tip_text_factory")) return tip;
    return other;
}

std::atomic<bool> hidePopups{false};

// a popup or tip the same as the last one built in this scene comes again within half its display time; the shown
// one is still on screen and stays there longer than until then, so building it again would only restart its
// timer. Repeats past that are built, so a text the server keeps sending never runs out.
bool repeat(Kind kind, uintptr_t closure, uintptr_t data, ULONGLONG now) {
    JsonHash j;
    j.value(data + 8, 0);
    auto& l = last[kind];
    if (!j.ok) {
        l = {};
        return false;
    }
    if (l.scene == closure && l.hash == j.h && now - l.at < l.hold) return true;
    const auto hold = j.wait > 0.0 ? ULONGLONG(j.wait * 500.0) : 0;
    l = {closure, j.h, now, std::min(hold, maxHold)};
    return false;
}

#ifdef FACET_PLAYTEST
std::string known(const char* name) {
    static constexpr const char* game[] = {"item_text_factory", "hud_tip_text_factory", "hud_title_text_factory",
                                           "hud_actionbar_text_factory", "chat_item_factory", "toast_factory",
                                           "sidebar_section_factory", "subtitle_container_factory",
                                           "subtitle_item_factory", "item_lock_notification_factory"};
    for (auto* g : game)
        if (!std::strcmp(g, name)) return name;
    unsigned h = 2166136261u;
    for (const char* c = name; *c; ++c) h = (h ^ static_cast<unsigned char>(*c)) * 16777619u;
    return std::format("pack factory {:08x}", h);
}

void noteRequest(const char* name, long long ticks) {
    unsigned long long h = 0xcbf29ce484222325ull;
    for (const char* c = name; *c; ++c) h = (h ^ static_cast<unsigned char>(*c)) * 0x100000001b3ull;
    size_t i = 0;
    while (i < requestedCount && requested[i].hash != h) ++i;
    if (i == requestedCount) {
        if (requestedCount == requested.size()) return;
        requested[i].hash = h;
        std::snprintf(requested[i].name, sizeof(requested[i].name), "%s", name);
        ++requestedCount;
    }
    ++requested[i].calls;
    requested[i].ticks += ticks;
}
#endif

void report() {
    const ULONGLONG now = GetTickCount64();
    if (now < nextLog) return;
    const bool first = !nextLog;
    nextLog = now + 60000;
    if (first) return;
    logger::info("ui boost: {} view bindings set up with two copies fewer in the last minute", wrapped.exchange(0));
    if (counts[popup].built || counts[popup].repeats || counts[popup].hidden || counts[tip].built || counts[tip].hidden)
        logger::info("ui boost: {} popup texts built, {} repeats skipped, {} hidden; {} tips built, {} hidden",
                     counts[popup].built, counts[popup].repeats, counts[popup].hidden, counts[tip].built,
                     counts[tip].hidden);
    counts = {};
    if (chat.paced || chat.dropped || chat.atOnce)
        logger::info("ui boost: {} chat lines built, {} of them spread over later frames (at most {} waiting, longest "
                     "wait {} ms), {} at once (a chat reset, the hud opening or "
                     "ticking again), {} dropped by a chat reset or a closed hud",
                     chat.built, chat.paced, chat.kept, chat.longestWait, chat.atOnce, chat.dropped);
    chat = {};
#ifdef FACET_PLAYTEST
    std::string out;
    for (size_t i = 0; i < requestedCount; ++i) {
        auto& r = requested[i];
        if (!r.calls) continue;
        if (!out.empty()) out += "; ";
        out += std::format("{} {}x {:.0f} ms", known(r.name), r.calls, double(r.ticks) * 1000.0 / double(qpf.QuadPart));
        r.calls = 0;
        r.ticks = 0;
    }
    if (!out.empty()) logger::info("ui requests: {}", out);
#endif
}

void request(uintptr_t closure, uintptr_t name, uintptr_t data) {
    hook::Active hold;
    bool skip = false;
    char text[40]{};
    if (self && self->enabled())
        guard::call("ui boost", [&] {
            report();
            if (!nameOf(name, text)) return;
            const Kind kind = kindOf(text);
            if (kind == other) return;
            if (hidePopups.load(std::memory_order_relaxed)) {
                ++counts[kind].hidden;
                skip = true;
                return;
            }
            if (repeat(kind, closure, data, GetTickCount64())) {
                ++counts[kind].repeats;
                skip = true;
                return;
            }
            ++counts[kind].built;
            builtThisSecond.fetch_add(1, std::memory_order_relaxed);
        });
    if (skip) return;
#ifdef FACET_PLAYTEST
    LARGE_INTEGER start, end;
    QueryPerformanceCounter(&start);
    originalRequest(closure, name, data);
    QueryPerformanceCounter(&end);
    guard::call("ui boost", [&] {
        if (!text[0] && !nameOf(name, text)) return;
        noteRequest(text, end.QuadPart - start.QuadPart);
        uiwork::asked(text, start.QuadPart);
    });
#else
    originalRequest(closure, name, data);
#endif
}
// 1.26.65: HudScreenController::addChatMessage (+0x4B74D10: controller, const std::string& text, float seconds)
// fills a data bag with the text and asks the scene for one "chat_item_factory" build. The hud tick (+0x4B5EB40)
// calls it for every chat message GuiData has not shown yet, all in the same tick, and the scene sets up every new
// control's bindings in its next update. A server pack whose chat line holds about 300 view bindings costs about
// 3 ms to build and the same again to set up, so a burst of chat lines (a kill, a round start, the join messages)
// froze the game for 100 to 180 ms in 0.3.8-test12. Lines past the first few milliseconds of a frame are kept and
// built by the next hud ticks of the same controller, in order; a line never waits longer than maxWait. The hud
// tick clears and re-adds every chat line when its reset flag (+0x1115) is set, so kept lines of that controller
// are dropped first. Only lines a hud tick adds while the hud keeps ticking are spread: a reset, the first tick
// after the hud was not ticked for a while and the re-add when the hud opens (+0x4B6FB02) build at once, as the
// game does, because there the player looks at a chat that would fill line by line (0.3.8-test13). A line is built
// from a copy of its text in MSVC's std::string layout, which the callee only reads.
using AddChatFn = void (*)(uintptr_t controller, uintptr_t text, float seconds);
using TickFn = unsigned long long (*)(uintptr_t controller, uintptr_t a, uintptr_t b, uintptr_t c);
AddChatFn originalAddChat = nullptr;
TickFn originalTick = nullptr;
bool chatHooked = false;
std::atomic<bool> paceChat{true};
int chatReset = -1;

constexpr ULONGLONG maxWait = 1000;
constexpr size_t maxKept = 256;
constexpr ULONGLONG idleMs = 250;

// the controller whose tick is running on this thread, and whether that tick only catches up
struct Ticking {
    uintptr_t controller = 0;
    bool catchUp = false;
};
thread_local Ticking ticking;

struct LastTick {
    uintptr_t controller = 0;
    ULONGLONG at = 0;
};
std::array<LastTick, 8> lastTicks{};

// true when this controller ticked within idleMs before now
bool tickedRecently(uintptr_t controller, ULONGLONG now) {
    LastTick* slot = &lastTicks[0];
    for (auto& t : lastTicks) {
        if (t.controller == controller) {
            const bool recent = now - t.at <= idleMs;
            t.at = now;
            return recent;
        }
        if (t.at < slot->at) slot = &t;
    }
    *slot = {controller, now};
    return false;
}

struct Line {
    uintptr_t controller = 0;
    std::string text;
    float seconds = 0.0f;
    ULONGLONG at = 0;
};
std::deque<Line> kept;

struct MsvcString {
    union {
        char inline_[16];
        const char* heap;
    } data{};
    size_t size = 0, capacity = 15;

    explicit MsvcString(const std::string& s) : size(s.size()) {
        if (s.size() < 16) {
            std::memcpy(data.inline_, s.c_str(), s.size() + 1);
        } else {
            data.heap = s.c_str();
            capacity = s.size();
        }
    }
};
static_assert(sizeof(MsvcString) == 32);

LARGE_INTEGER chatQpf{};
long long budgetTicks = 0;
struct Budget {
    unsigned frame = ~0u;
    long long start = 0, spent = 0;
    unsigned built = 0;
} budget;

long long qpc() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

// a new frame once the swapchain presented again, or after 16 ms when Facet sees no Presents
bool room(long long now) {
    const unsigned frame = frames::count();
    if (frame != budget.frame || now - budget.start > chatQpf.QuadPart / 60) budget = {frame, now, 0, 0};
    return !budget.built || budget.spent < budgetTicks;
}

void spend(long long start, long long end) {
    budget.spent += end - start;
    ++budget.built;
    ++chat.built;
    chatThisSecond.fetch_add(1, std::memory_order_relaxed);
}

bool readText(uintptr_t s, std::string& out) {
    size_t size = 0, cap = 0;
    if (!mem::read(s + 0x10, size) || !mem::read(s + 0x18, cap) || size > 0x10000) return false;
    uintptr_t chars = s;
    if (cap >= 16 && !mem::read(s, chars)) return false;
    out.resize(size);
    return !size || mem::readBytes(chars, out.data(), size);
}

void buildKept(uintptr_t controller, bool all);

bool pacing(uintptr_t controller) {
    return self && self->enabled() && paceChat.load(std::memory_order_relaxed) &&
           ticking.controller == controller && !ticking.catchUp;
}

void addChat(uintptr_t controller, uintptr_t text, float seconds) {
    hook::Active hold;
    bool keep = false;
    if (!pacing(controller)) {
        bool any = false;
        guard::call("ui boost", [&] {
            any = std::any_of(kept.begin(), kept.end(), [&](const Line& l) { return l.controller == controller; });
            if (self && self->enabled() && paceChat.load(std::memory_order_relaxed)) ++chat.atOnce;
        });
        if (any) buildKept(controller, true);
    } else {
        guard::call("ui boost", [&] {
            const long long now = qpc();
            const ULONGLONG ms = GetTickCount64();
            // a controller that has not ticked for this long is gone, and its lines would have run out anyway
            while (!kept.empty() && ms - kept.front().at > 30000) {
                kept.pop_front();
                ++chat.dropped;
            }
            bool waiting = false;
            for (auto& l : kept)
                if (l.controller == controller) {
                    waiting = true;
                    break;
                }
            if (!waiting && room(now)) return;
            if (kept.size() >= maxKept) return;
            Line l{controller, {}, seconds, ms};
            if (!readText(text, l.text)) return;
            kept.push_back(std::move(l));
            ++chat.paced;
            chat.kept = std::max<unsigned>(chat.kept, unsigned(kept.size()));
            keep = true;
        });
    }
    if (keep) return;
    const long long start = qpc();
    originalAddChat(controller, text, seconds);
    const long long end = qpc();
    guard::call("ui boost", [&] { spend(start, end); });
}

// takes the oldest kept line of this controller that may be built now
bool nextLine(uintptr_t controller, bool all, Line& out) {
    bool found = false;
    guard::call("ui boost", [&] {
        const ULONGLONG now = GetTickCount64();
        for (auto it = kept.begin(); it != kept.end(); ++it) {
            if (it->controller != controller) continue;
            if (!all && now - it->at < maxWait && !room(qpc())) return;
            chat.longestWait = std::max(chat.longestWait, now - it->at);
            out = std::move(*it);
            kept.erase(it);
            found = true;
            return;
        }
    });
    return found;
}

void buildKept(uintptr_t controller, bool all) {
    Line line;
    while (nextLine(controller, all, line)) {
        const MsvcString text(line.text);
        const long long start = qpc();
        originalAddChat(controller, reinterpret_cast<uintptr_t>(&text), line.seconds);
        const long long end = qpc();
        guard::call("ui boost", [&] { spend(start, end); });
    }
}

unsigned long long tick(uintptr_t controller, uintptr_t a, uintptr_t b, uintptr_t c) {
    hook::Active hold;
    bool any = false, all = false, catchUp = false;
    guard::call("ui boost", [&] {
        unsigned char reset = 0;
        const bool resetting = chatReset >= 0 && mem::read(controller + uintptr_t(chatReset), reset) && reset == 1;
        catchUp = !tickedRecently(controller, GetTickCount64()) || resetting;
        any = std::any_of(kept.begin(), kept.end(), [&](const Line& l) { return l.controller == controller; });
        if (any && resetting) {
            const auto before = kept.size();
            std::erase_if(kept, [&](const Line& l) { return l.controller == controller; });
            chat.dropped += unsigned(before - kept.size());
            any = false;
        }
        all = catchUp || !(self && self->enabled() && paceChat.load(std::memory_order_relaxed));
    });
    if (any) buildKept(controller, all);
    const Ticking outer = ticking;
    ticking = {controller, catchUp};
#ifdef FACET_PLAYTEST
    const long long start = qpc();
    const auto result = originalTick(controller, a, b, c);
    uiwork::hudTick(start, qpc());
#else
    const auto result = originalTick(controller, a, b, c);
#endif
    ticking = outer;
    return result;
}

uintptr_t registerNotification(uintptr_t bag, uintptr_t source, uintptr_t target, uintptr_t control, uintptr_t fn) {
    hook::Active hold;
    if (self && self->enabled())
        guard::call("ui boost", [&] {
            wrap(fn);
            report();
        });
    return original(bag, source, target, control, fn);
}

}

UiBoost::UiBoost()
    : Module("UI Boost",
             "Server menus, scoreboards and HUDs from a resource pack can make the game build many UI elements in a "
             "row, which shows up as dropped frames. Server Lag Fix lets Minecraft set those elements up with fewer "
             "copies, spreads bursts of chat lines over a few frames and skips popup texts that only repeat the one "
             "already on screen. What you see stays the same.") {
    present("Server Lag Fix", "Visual", "boost", "Fewer frame drops from heavy server UIs.");
    self = this;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    imageStart = base;
    imageEnd = base + nt->OptionalHeader.SizeOfImage;
    const char* name = "UIPropertyBag::registerForPropertyChangedNotification";
    const uintptr_t fn = sigs::address(name);
    if (!fn) {
        logger::warn("ui boost: signature not found, the module stays grey");
        return;
    }
    installed = hook::install(name, reinterpret_cast<void*>(fn), registerNotification, &original);
    if (installed) logger::info("ui boost hook installed");
    hidePopups = setting("hidePopups", false);
#ifdef FACET_PLAYTEST
    QueryPerformanceFrequency(&qpf);
#endif
    const char* requestName = "UIScene::factoryRequest";
    if (const uintptr_t at = sigs::address(requestName)) {
        requestsHooked = hook::install(requestName, reinterpret_cast<void*>(at), request, &originalRequest);
        if (requestsHooked) logger::info("ui boost: popup hook installed");
    } else {
        logger::warn("ui boost: no signature for factory requests, popups are built as usual");
    }
    paceChat = setting("paceChat", true);
    QueryPerformanceFrequency(&chatQpf);
    budgetTicks = chatQpf.QuadPart * 2 / 1000;
    chatReset = sigs::offset("hud.chatReset");
    const char* addName = "HudScreenController::addChatMessage";
    const char* tickName = "HudScreenController::tick";
    const uintptr_t addAt = sigs::address(addName), tickAt = sigs::address(tickName);
    if (!addAt || !tickAt) {
        logger::warn("ui boost: no signature for {}, chat lines are built as usual", addAt ? tickName : addName);
        return;
    }
    if (!hook::install(tickName, reinterpret_cast<void*>(tickAt), tick, &originalTick)) return;
    chatHooked = hook::install(addName, reinterpret_cast<void*>(addAt), addChat, &originalAddChat);
    if (chatHooked) logger::info("ui boost: chat hook installed");
}

bool UiBoost::available() const { return installed; }

void UiBoost::drawSettings() {
    bool hide = hidePopups.load();
    if (theme::toggleRow("Hide server popup texts", hide, requestsHooked)) {
        hidePopups = !hide;
        settings()["hidePopups"] = !hide;
        saved();
    }
    theme::hint("Some servers send a popup text above the hotbar many times a second, and their resource pack "
                "rebuilds a whole element for each one. Hiding them removes those frame drops, but you no longer see "
                "what the server writes there.");
    bool pace = paceChat.load();
    if (theme::toggleRow("Spread chat bursts", pace, chatHooked)) {
        paceChat = !pace;
        settings()["paceChat"] = !pace;
        saved();
    }
    theme::hint("When a server sends several chat lines at once, Minecraft builds them all in one frame, which can "
                "freeze the game for a moment with a heavy resource pack. This builds them one frame after the other "
                "instead, a few milliseconds apart.");
    theme::hint("Turn Server Lag Fix off if a server menu ever looks wrong.");
}

unsigned uiboost::takeBuilt() { return builtThisSecond.exchange(0); }

unsigned uiboost::takeChat() { return chatThisSecond.exchange(0); }

static const i18n::Entry german[] = {
    {"Fewer frame drops from heavy server UIs.", "Weniger FPS-Einbrüche durch aufwendige Server-UIs."},
    {"Server menus, scoreboards and HUDs from a resource pack can make the game build many UI elements in a row, "
     "which shows up as dropped frames. Server Lag Fix lets Minecraft set those elements up with fewer copies, spreads "
     "bursts of chat lines over a few frames and skips popup texts that only repeat the one already on screen. "
     "What you see stays the same.",
     "Menüs, Scoreboards und HUDs aus dem Ressourcenpaket eines Servers können das Spiel viele UI-Elemente "
     "hintereinander bauen lassen, das merkst du als FPS-Einbrüche. Server Lag Fix lässt Minecraft diese Elemente mit "
     "weniger Kopien aufbauen, verteilt mehrere Chatzeilen auf ein paar Frames und überspringt Popup-Texte, die "
     "nur den schon sichtbaren wiederholen. Was du siehst, bleibt gleich."},
    {"Spread chat bursts", "Chat-Schübe verteilen"},
    {"When a server sends several chat lines at once, Minecraft builds them all in one frame, which can freeze the "
     "game for a moment with a heavy resource pack. This builds them one frame after the other instead, a few "
     "milliseconds apart.",
     "Schickt ein Server mehrere Chatzeilen auf einmal, baut Minecraft alle im selben Frame, und mit einem "
     "aufwendigen Ressourcenpaket hängt das Spiel dann kurz. Das hier baut sie stattdessen Frame für Frame, nur "
     "ein paar Millisekunden versetzt."},
    {"Hide server popup texts", "Popup-Texte vom Server ausblenden"},
    {"Some servers send a popup text above the hotbar many times a second, and their resource pack rebuilds a whole "
     "element for each one. Hiding them removes those frame drops, but you no longer see what the server writes "
     "there.",
     "Manche Server schicken mehrmals pro Sekunde einen Popup-Text über die Hotbar, und ihr Ressourcenpaket baut "
     "dafür jedes Mal ein ganzes Element neu. Ausblenden nimmt diese FPS-Einbrüche weg, dafür siehst du nicht mehr, "
     "was der Server dort schreibt."},
    {"Turn Server Lag Fix off if a server menu ever looks wrong.",
     "Schalte Server Lag Fix aus, falls ein Server-Menü einmal falsch aussieht."},
};
static const i18n::Table table(german);
