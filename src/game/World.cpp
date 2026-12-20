#include "World.hpp"
#include "Memory.hpp"
#include "core/Cost.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "hook/Hook.hpp"
#include "sig/Scanner.hpp"
#include "sig/Sigs.hpp"

#include <windows.h>

#include <array>
#include <atomic>
#include <mutex>
#include <vector>

namespace world {

namespace {

// LocalPlayer::normalTick (1.26.65: +0x6DA33C0) takes only the player and runs once per tick on the game thread.
// ServerPlayer and the base Player have their own, so a singleplayer world never reaches this with a server player.
using TickFn = void (*)(void*);
TickFn originalTick = nullptr;
bool installed = false;
// game virtuals are only called by slot number when sigs.json has an entry for exactly this version
bool exact = false;
std::vector<scanner::Region> code;

std::mutex listenerLock;
std::atomic<unsigned long long> tickCount{0};
std::atomic<DWORD> tickThreadId{0};
std::atomic<unsigned> tickCpu{0};
struct Listener {
    std::function<void(uintptr_t)> fn;
    const char* who;
};
constexpr size_t maxListeners = 64;
std::array<Listener, maxListeners> listeners{};
std::atomic<size_t> listenerCount{0};

bool inGame(uintptr_t fn) {
    for (auto& r : code)
        if (fn >= r.start && fn < r.start + r.size) return true;
    return false;
}

uintptr_t field(uintptr_t base, const char* name) {
    int at = sigs::offset(name);
    return base && at >= 0 ? mem::pointer(base + at) : 0;
}

// a virtual of the object, only while its table slot still points into the game's own code
uintptr_t virtualOf(uintptr_t object, const char* slot) {
    int index = sigs::offset(slot);
    if (!exact || index < 0 || !object) return 0;
    uintptr_t table = mem::pointer(object);
    if (!table) return 0;
    uintptr_t fn = mem::pointer(table + uintptr_t(index) * 8);
    return inGame(fn) ? fn : 0;
}

// Level+0x1f0 (1.26.70: +0x1e8) points at the HitResult the client picks every frame (Level vtable 0xa78 returns it)
uintptr_t hitResult(uintptr_t player) { return field(field(player, "actor.level"), "level.hitResult"); }

void tick(void* player) {
    hook::Active active;
    originalTick(player);
    guard::call("player tick", [&] {
        tickCount.fetch_add(1, std::memory_order_relaxed);
        tickThreadId.store(GetCurrentThreadId(), std::memory_order_relaxed);
        PROCESSOR_NUMBER cpu;
        GetCurrentProcessorNumberEx(&cpu);
        tickCpu.store(unsigned(cpu.Group) << 8 | cpu.Number, std::memory_order_relaxed);
        // append-only: a slot is written before the count that publishes it, so the tick reads without a lock
        size_t n = listenerCount.load(std::memory_order_acquire);
        for (size_t i = 0; i < n; i++) {
            auto& l = listeners[i];
            LARGE_INTEGER a, b;
            QueryPerformanceCounter(&a);
            l.fn(reinterpret_cast<uintptr_t>(player));
            QueryPerformanceCounter(&b);
            cost::add(l.who, b.QuadPart - a.QuadPart);
        }
    });
}

}

void init() {
    uintptr_t target = sigs::address("LocalPlayer::normalTick");
    if (!target) {
        logger::warn("player tick: signature not found, anchor charge stays grey and the crosshair has no target colour");
        return;
    }
    // Block reads call game virtuals by slot number, and a slot that moved in an update means a wrong call, so an
    // older version's entry is not good enough for them. The tick itself only takes `this` and is hooked anyway.
    auto s = sigs::stats();
    code = scanner::codeRegions(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)));
    exact = !s.game.empty() && s.game == s.matched;
    if (!exact) logger::warn("player tick: signatures are for {}, not {}, block reads (anchor charge, glowstone guard) stay off", s.matched, s.game);
    installed = hook::create("LocalPlayer::normalTick", reinterpret_cast<void*>(target), tick, &originalTick);
    if (installed) logger::info("player tick hook created");
}

bool hooked() { return installed; }

unsigned long long ticks() { return tickCount.load(std::memory_order_relaxed); }

unsigned long tickThread() { return tickThreadId.load(std::memory_order_relaxed); }

unsigned tickProcessor() { return tickCpu.load(std::memory_order_relaxed); }

bool blocksReadable() { return installed && exact; }

void onTick(std::function<void(uintptr_t)> listener, const char* who) {
    std::scoped_lock g(listenerLock);
    size_t n = listenerCount.load(std::memory_order_relaxed);
    if (n >= maxListeners) {
        logger::warn("world::onTick limit reached");
        return;
    }
    listeners[n] = {std::move(listener), who};
    listenerCount.store(n + 1, std::memory_order_release);
}

int hitType(uintptr_t player) {
    uintptr_t hit = hitResult(player);
    int type = sigs::offset("hit.type");
    return hit && type >= 0 ? mem::get<int>(hit + type, -1) : -1;
}

// Type 0 is a block, with its BlockPos at +0x20. The Dimension at Actor+0x1f0 hands out its BlockSource through
// vtable slot 13, and BlockSource slot 2 is getBlock(const BlockPos&), the same two calls RespawnAnchorBlock makes
// on use.
uintptr_t targetBlock(uintptr_t player, BlockPos& pos) {
    uintptr_t hit = hitResult(player);
    int type = sigs::offset("hit.type"), at = sigs::offset("hit.block");
    if (!hit || type < 0 || at < 0 || mem::get<int>(hit + type, -1) != 0 || !mem::read(hit + at, pos)) return 0;
    return blockAt(player, pos);
}

uintptr_t blockAt(uintptr_t player, const BlockPos& pos) {
    uintptr_t dimension = field(player, "actor.dimension");
    auto source = reinterpret_cast<uintptr_t (*)(uintptr_t)>(virtualOf(dimension, "dimension.blockSource"));
    if (!source) return 0;
    uintptr_t region = source(dimension);
    auto getBlock = reinterpret_cast<uintptr_t (*)(uintptr_t, const BlockPos*)>(virtualOf(region, "blockSource.getBlock"));
    return getBlock ? getBlock(region, &pos) : 0;
}

// Actor vtable slot 77 (+0x268) is getCarriedItem, returning a reference; ItemInHandRenderer::tick (+0x5316700) asks
// the local player for its main-hand stack through it every tick.
uintptr_t carriedItem(uintptr_t player) {
    auto get = reinterpret_cast<uintptr_t (*)(uintptr_t)>(virtualOf(player, "actor.carriedItem"));
    return get ? get(player) : 0;
}

// What Block::getState<int> inlines: BlockLegacy (Block+0x68) keeps a std::map from state id to where the state sits
// in the Block's packed data (Block+0x120, 1.26.70: +0x128). MSVC tree node: left +0, right +0x10, head flag +0x19,
// key +0x20, then the state's bit count at +0x2c and its last bit at +0x30.
int state(uintptr_t block, int id) {
    uintptr_t legacy = field(block, "block.legacy");
    int data = sigs::offset("block.data");
    uintptr_t head = field(legacy, "legacy.states");
    if (!head || data < 0 || id < 0) return -1;
    uintptr_t found = head, node = mem::pointer(head + 8);
    for (int depth = 0; node && depth < 64 && !mem::get<uint8_t>(node + 0x19, 1); depth++) {
        if (mem::get<uint64_t>(node + 0x20) < uint64_t(id)) {
            node = mem::pointer(node + 0x10);
        } else {
            found = node;
            node = mem::pointer(node);
        }
    }
    if (found == head || mem::get<uint64_t>(found + 0x20) != uint64_t(id)) return -1;
    uint32_t bits = mem::get<uint32_t>(found + 0x2c), last = mem::get<uint32_t>(found + 0x30);
    if (bits == 0 || bits > 16 || last >= 16 || last + 1 < bits) return -1;
    uint32_t packed = mem::get<uint16_t>(block + data);
    return int((packed >> (last + 1 - bits)) & (0xFFFFu >> (16 - bits)));
}

}
