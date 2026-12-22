#include "Game.hpp"
#include "Ecs.hpp"
#include "World.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "hook/Hook.hpp"
#include "sig/Scanner.hpp"
#include "sig/Sigs.hpp"

#include <windows.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

namespace game {

namespace {

// GameMode::attack(Actor&) and SurvivalMode::attack both jump into one function with the target in rdx
// (1.26.65: +0x3769090). The return value is passed on as a whole register.
using AttackFn = uintptr_t (*)(void*, void*, uintptr_t, uintptr_t);
AttackFn originalAttack = nullptr;
bool hooked = false;

std::mutex listenerLock;
std::vector<std::function<void(const Ref&)>> listeners;

constexpr uint32_t typeComponent = ecs::typeHash("ActorTypeComponent");
constexpr uint32_t shapeComponent = ecs::typeHash("AABBShapeComponent");
constexpr uint32_t flagComponent = ecs::typeHash("ActorDataFlagComponent");

struct Hidden {
    Ref ref;
    ULONGLONG until = 0;
    std::array<uint8_t, 32> shape{};
    bool hadFlag = false;
};

// Every write into the registry happens on the game thread, in the attack hook and the local player's tick, so it
// never races entt moving or freeing a component. Other threads only ask for the put-back.
std::mutex hiddenLock;
std::vector<Hidden> hidden;
std::atomic<bool> putBackAll{false};
std::atomic<bool> closing{false};
// the local player's registry, so a server player's attack in singleplayer and a left world are never written to
std::atomic<uintptr_t> localRegistry{0};

Ref refOf(uintptr_t actor) {
    int reg = sigs::offset("actor.registry"), id = sigs::offset("actor.id");
    if (!actor || reg < 0 || id < 0) return {};
    return {mem::pointer(actor + reg), mem::get<uint32_t>(actor + id)};
}

uintptr_t at(const Ref& e, uint32_t hash, const char* stride) {
    auto l = ecs::layout();
    if (!e.registry || !l.ok()) return 0;
    return ecs::component(l, ecs::pool(l, e.registry, hash), e.id, sigs::offset(stride));
}

uintptr_t attack(void* mode, void* actor, uintptr_t a, uintptr_t b) {
    hook::Active active;
    uintptr_t r = originalAttack(mode, actor, a, b);
    guard::call("attack", [&] {
        Ref e = refOf(reinterpret_cast<uintptr_t>(actor));
        if (!e.registry) return;
        decltype(listeners) now;
        {
            std::scoped_lock g(listenerLock);
            now = listeners;
        }
        for (auto& l : now) l(e);
    });
    return r;
}

// The shape is moved far below the world: the crosshair, collision and the placement check of the next crystal no
// longer find it, and the renderer culls it with its box. The invisible flag hides it where culling doesn't.
void apply(Hidden& h, uintptr_t shape) {
    uintptr_t flags = at(h.ref, flagComponent, "ActorDataFlagComponent");
    int bit = sigs::offset("flag.invisible");
    int flagStride = sigs::offset("ActorDataFlagComponent");
    if (shape) {
        float box[6];
        std::memcpy(box, h.shape.data(), sizeof(box));
        float x = box[0], z = box[2];
        float away[6] = {x, -4096.f, z, x, -4096.f, z};
        mem::writeLive(shape, away);
    }
    if (flags && bit >= 0 && bit / 8 < flagStride) {
        uint8_t byte = 0;
        if (mem::read(flags + bit / 8, byte)) mem::writeLive<uint8_t>(flags + bit / 8, uint8_t(byte | (1u << (bit % 8))));
    }
}

void restore(const Hidden& h, uintptr_t shape) {
    uintptr_t flags = at(h.ref, flagComponent, "ActorDataFlagComponent");
    int bit = sigs::offset("flag.invisible");
    int flagStride = sigs::offset("ActorDataFlagComponent");
    if (shape) mem::writeLive(shape, h.shape);
    if (flags && bit >= 0 && bit / 8 < flagStride && !h.hadFlag) {
        uint8_t byte = 0;
        if (mem::read(flags + bit / 8, byte)) mem::writeLive<uint8_t>(flags + bit / 8, uint8_t(byte & ~(1u << (bit % 8))));
    }
}

void playerTick(uintptr_t player) {
    Ref self = refOf(player);
    localRegistry = self.registry;
    std::vector<Hidden> work;
    bool all = false;
    {
        std::scoped_lock g(hiddenLock);
        all = putBackAll.exchange(false);
        if (hidden.empty()) return;
        work.swap(hidden);
    }
    // all ECS/memory/log calls run outside hiddenLock so a fault never leaves the lock held
    ULONGLONG now = GetTickCount64();
    std::erase_if(work, [&](Hidden& h) {
        // another world's registry may already be freed, so nothing is written there
        if (!self.registry || h.ref.registry != self.registry) return true;
        // gone from the registry (or its id reused under a new version): the server removed it, nothing to undo
        uintptr_t shape = at(h.ref, shapeComponent, "AABBShapeComponent");
        if (!shape) return true;
        if (all || now >= h.until) {
            restore(h, shape);
            if (!all) {
                static std::atomic<bool> reported{false};
                if (!reported.load(std::memory_order_relaxed) && !reported.exchange(true, std::memory_order_relaxed))
                    logger::info("crystal optimizer: restored a crystal after the wait");
            }
            return true;
        }
        apply(h, shape);
        return false;
    });
    if (!work.empty() && !closing) {
        std::scoped_lock g(hiddenLock);
        for (auto& h : work) {
            bool dup = false;
            for (auto& cur : hidden)
                if (cur.ref == h.ref) {
                    dup = true;
                    break;
                }
            if (!dup) hidden.push_back(h);
        }
    }
}

}

void init() {
    world::onTick(playerTick, "Crystal Optimizer tick");
    uintptr_t stub = sigs::address("SurvivalMode::attack");
    int jmp = sigs::offset("attack.jmp");
    if (!stub || jmp < 0 || mem::get<uint8_t>(stub + jmp) != 0xE9) {
        logger::warn("attack hook: signature not found, crystal modules stay grey");
        return;
    }
    void* target = reinterpret_cast<void*>(scanner::resolveRip(stub + jmp, 1, 5));
    hooked = hook::create("GameMode::attack", target, attack, &originalAttack);
    if (hooked) logger::info("attack hook created");
}

// The put-back runs in the next player tick. Without one (menu, world left) the registry may be gone, so whatever
// is left is dropped without writing.
void shutdown() {
    closing = true;
    putBackAll = true;
    for (int i = 0; i < 30 && hiddenCount(); i++) Sleep(10);
    std::scoped_lock g(hiddenLock);
    hidden.clear();
}

bool attackHooked() { return hooked; }

void onAttack(std::function<void(const Ref&)> listener) {
    std::scoped_lock g(listenerLock);
    listeners.push_back(std::move(listener));
}

bool isCrystal(const Ref& e) {
    uintptr_t type = at(e, typeComponent, "ActorTypeComponent");
    int crystal = sigs::offset("type.crystal");
    return type && crystal >= 0 && mem::get<int>(type, -1) == crystal;
}

bool isPlayer(const Ref& e) {
    uintptr_t type = at(e, typeComponent, "ActorTypeComponent");
    int player = sigs::offset("type.player");
    return type && player >= 0 && mem::get<int>(type, -1) == player;
}

bool center(const Ref& e, float out[3]) {
    float box[6];
    bool saved = false;
    {
        // a crystal Crystal Optimizer moved away still has its real box here
        std::scoped_lock g(hiddenLock);
        for (const auto& h : hidden)
            if (h.ref == e) {
                std::memcpy(box, h.shape.data(), sizeof(box));
                saved = true;
                break;
            }
    }
    uintptr_t shape = saved ? 0 : at(e, shapeComponent, "AABBShapeComponent");
    if (!saved && (!shape || !mem::read(shape, box))) return false;
    for (int i = 0; i < 3; i++) out[i] = (box[i] + box[i + 3]) * 0.5f;
    return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
}

bool box(const Ref& e, float out[6]) {
    float b[6];
    uintptr_t shape = at(e, shapeComponent, "AABBShapeComponent");
    if (!shape || !mem::read(shape, b)) return false;
    for (int i = 0; i < 6; i++) {
        if (!std::isfinite(b[i])) return false;
        out[i] = b[i];
    }
    return true;
}

bool hide(const Ref& e, int ms) {
    uintptr_t local = localRegistry;
    if (closing || !world::hooked() || !local || e.registry != local) return false;
    if (sigs::offset("AABBShapeComponent") != int(Hidden{}.shape.size())) return false;
    ULONGLONG until = GetTickCount64() + ULONGLONG(ms);
    {
        std::scoped_lock g(hiddenLock);
        for (auto& h : hidden)
            if (h.ref == e) {
                h.until = until;
                return false;
            }
    }
    uintptr_t shape = at(e, shapeComponent, "AABBShapeComponent");
    if (!shape) return false;
    Hidden h{e, until};
    if (!mem::readBytes(shape, h.shape.data(), h.shape.size())) return false;
    uintptr_t flags = at(e, flagComponent, "ActorDataFlagComponent");
    int bit = sigs::offset("flag.invisible");
    int flagStride = sigs::offset("ActorDataFlagComponent");
    uint8_t byte = 0;
    h.hadFlag = flags && bit >= 0 && bit / 8 < flagStride && mem::read(flags + bit / 8, byte) && ((byte >> (bit % 8)) & 1);
    apply(h, shape);
    static std::atomic<bool> reported{false};
    if (!reported.load(std::memory_order_relaxed) && !reported.exchange(true, std::memory_order_relaxed))
        logger::info("crystal optimizer: hid a crystal");
    std::scoped_lock g(hiddenLock);
    if (closing) return false;
    for (auto& cur : hidden)
        if (cur.ref == e) {
            cur.until = until;
            return false;
        }
    hidden.push_back(h);
    return true;
}

void unhideAll() { putBackAll = true; }

int hiddenCount() {
    std::scoped_lock g(hiddenLock);
    return int(hidden.size());
}

}
