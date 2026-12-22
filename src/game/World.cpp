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
#include <cstring>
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
    const char* who = nullptr;
    guard::Rest rest;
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

// The Dimension at Actor+0x1f0 hands out its BlockSource through vtable slot 13, the call RespawnAnchorBlock makes on
// use before it reads the anchor.
uintptr_t regionOf(uintptr_t player) {
    uintptr_t dimension = field(player, "actor.dimension");
    auto source = reinterpret_cast<uintptr_t (*)(uintptr_t)>(virtualOf(dimension, "dimension.blockSource"));
    return source ? source(dimension) : 0;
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
            // a guard of its own, so one listener that faults never keeps the ones after it from running
            guard::call(l.rest, l.who, [&] { l.fn(reinterpret_cast<uintptr_t>(player)); });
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
    listeners[n].fn = std::move(listener);
    listeners[n].who = who;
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
    uintptr_t region = regionOf(player);
    auto getBlock = reinterpret_cast<uintptr_t (*)(uintptr_t, const BlockPos*)>(virtualOf(region, "blockSource.getBlock"));
    return getBlock ? getBlock(region, &pos) : 0;
}

// BlockSource slot 33 (1.26.65: 32) is setBlock(pos, block, update flags, ActorBlockSyncMessage*, context), the call
// RespawnAnchorBlock makes when it charges (1.26.71: +0x95BBD6E). Every caller builds the 0x38-byte context the same
// way on its stack: zeros, a cause at +0x18 and its set flag at +0x1c. Flag 2 is the one the anchor and the
// server's block updates use; without flag 1 no neighbouring block is told, so nothing reacts to the change.
bool setBlock(uintptr_t player, const BlockPos& pos, uintptr_t block) {
    int cause = sigs::offset("setBlock.cause");
    uintptr_t region = regionOf(player);
    using SetFn = bool (*)(uintptr_t, const BlockPos*, uintptr_t, int, const void*, const void*);
    auto set = reinterpret_cast<SetFn>(virtualOf(region, "blockSource.setBlock"));
    if (!set || !block || cause < 0) return false;
    alignas(16) uint8_t context[0x38]{};
    std::memcpy(context + 0x18, &cause, sizeof(cause));
    context[0x1c] = 1;
    return set(region, &pos, block, 2, nullptr, context);
}

uintptr_t typeOf(uintptr_t block) { return field(block, "block.legacy"); }

uintptr_t defaultBlock(uintptr_t type) { return field(type, "legacy.defaultState"); }

// BlockTypeRegistry keeps every block type in a std::map<HashedString, shared_ptr<BlockLegacy>> at rva.blockTypes,
// the map its lookupByName (1.26.71: +0x4D50A90) searches. MSVC tree node: left +0, parent +8, right +0x10, head flag
// +0x19, the key's hash at +0x20 and its text from +0x28, the BlockLegacy at blockTypes.value. The text is a
// std::string (data or its buffer +0x28, size +0x38, capacity +0x40); since 1.26.70 it is a variant whose index sits
// at blockTypes.kind, and index 1 is a string_view (data +0x28, size +0x30).
int findTypes(const std::string_view* names, int count, uintptr_t* types) {
    for (int i = 0; i < count; i++) types[i] = 0;
    int rva = sigs::offset("rva.blockTypes"), value = sigs::offset("blockTypes.value");
    int kindAt = sigs::offset("blockTypes.kind");
    if (!exact || rva <= 0 || value <= 0) return 0;
    uintptr_t map = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + uintptr_t(rva);
    uintptr_t head = mem::pointer(map);
    uint64_t size = mem::get<uint64_t>(map + 8);
    if (!head || size == 0 || size > 100000 || !mem::get<uint8_t>(head + 0x19)) return 0;
    std::vector<uintptr_t> todo{mem::pointer(head + 8)};
    int found = 0;
    char text[64];
    for (uint64_t seen = 0; !todo.empty() && seen <= size && found < count;) {
        uintptr_t node = todo.back();
        todo.pop_back();
        if (!node || node == head || mem::get<uint8_t>(node + 0x19, 1)) continue;
        seen++;
        todo.push_back(mem::pointer(node));
        todo.push_back(mem::pointer(node + 0x10));
        uint8_t kind = kindAt >= 0 ? mem::get<uint8_t>(node + uintptr_t(kindAt), 0xff) : 0;
        uint64_t length = 0;
        uintptr_t data = 0;
        if (kind == 0) {
            length = mem::get<uint64_t>(node + 0x38);
            data = mem::get<uint64_t>(node + 0x40) >= 16 ? mem::pointer(node + 0x28) : node + 0x28;
        } else if (kind == 1) {
            data = mem::pointer(node + 0x28);
            length = mem::get<uint64_t>(node + 0x30);
        }
        if (!data || length == 0 || length >= sizeof(text) || !mem::readBytes(data, text, size_t(length))) continue;
        std::string_view name(text, size_t(length));
        for (int i = 0; i < count; i++) {
            if (types[i] || name != names[i]) continue;
            types[i] = mem::pointer(node + uintptr_t(value));
            if (types[i]) found++;
            break;
        }
    }
    return found;
}

uintptr_t dimensionOf(uintptr_t player) { return field(player, "actor.dimension"); }

uintptr_t levelOf(uintptr_t player) { return field(player, "actor.level"); }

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
