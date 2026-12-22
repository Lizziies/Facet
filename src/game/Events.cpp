#include "Events.hpp"
#include "Equipment.hpp"
#include "World.hpp"
#include "core/Client.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "Memory.hpp"
#include "hook/Hook.hpp"
#include "sig/Scanner.hpp"
#include "sig/Sigs.hpp"

#include <windows.h>

#include <array>
#include <atomic>
#include <cmath>
#include <mutex>

namespace events {

namespace {

// Player::handleEntityEvent(ActorEvent, int) (1.26.65: +0x2DC700, 1.26.71: +0x33B6AA0) is a ten-byte stub that
// every player object but the local one uses: `cmp dl, 65; jne Mob::handleEntityEvent; ret`. So the totem event of
// another player ends there, and every other event goes on to the mob's handler. dl is the event, r8d its data;
// the local player has its own override, which starts the pop animation.
using EventFn = void (*)(uintptr_t, uintptr_t, uintptr_t);
EventFn original = nullptr;
std::mutex installLock;
bool tried = false;
std::atomic<bool> in{false};
std::array<std::atomic<void (*)(const game::Ref&, int)>, 4> listeners{};
// the local player, from its tick: its own override doesn't end in the stub, but nothing of its own counts anyway
std::atomic<uintptr_t> self{0};

struct Strike {
    game::Ref who;
    float at[3]{};
    bool crystal = false;
    ULONGLONG when = 0;
};

// the last hits on players and crystals, game thread only
std::mutex strikeLock;
std::array<Strike, 24> strikes{};
size_t nextStrike = 0;

// an end crystal hurts within twice its power of 6 blocks; its blast lands within a few ticks of the hit
constexpr float blastReach = 12.f;
constexpr ULONGLONG blastMs = 5000;

void detour(uintptr_t actor, uintptr_t event, uintptr_t data) {
    hook::Active active;
    original(actor, event, data);
    // while Facet unloads, the listeners' modules are on their way out
    if (actor == self.load(std::memory_order_relaxed) || client::unloading()) return;
    guard::call("player events", [&] {
        game::Ref who = equip::refOf(actor);
        if (!who.registry) return;
        int id = int(uint8_t(event));
        static std::atomic<bool> pop{false}, death{false};
        if (id == Totem && !pop.exchange(true)) logger::info("player events: first totem pop of another player");
        if (id == Death && !death.exchange(true)) logger::info("player events: first death of another player");
        for (auto& l : listeners)
            if (auto fn = l.load(std::memory_order_acquire)) fn(who, id);
    });
}

void struck(const game::Ref& e) {
    Strike s;
    s.crystal = game::isCrystal(e);
    if (!s.crystal && !game::isPlayer(e)) return;
    if (s.crystal && !game::center(e, s.at)) return;
    s.who = e;
    s.when = GetTickCount64();
    std::scoped_lock g(strikeLock);
    strikes[nextStrike++ % strikes.size()] = s;
}

// The pattern covers the whole stub, so a client that hooked it before Facet hides it. The remote player's table still
// points at it (slot 68, 1.26.71: +0x105E13A0), which is only read with an entry for exactly this version.
uintptr_t target() {
    if (uintptr_t fn = sigs::address("Player::handleEntityEvent")) return fn;
    auto s = sigs::stats();
    int table = sigs::offset("rva.remotePlayer"), slot = sigs::offset("vtable.handleEntityEvent");
    if (s.game.empty() || s.game != s.matched || table < 0 || slot < 0) return 0;
    uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    uintptr_t fn = mem::pointer(base + uintptr_t(table) + uintptr_t(slot));
    for (const auto& r : scanner::codeRegions(base))
        if (fn >= r.start && fn < r.start + r.size) return fn;
    return 0;
}

}

bool found() {
    static std::atomic<int> known{-1};
    int k = known.load(std::memory_order_relaxed);
    if (k < 0) known.store(k = target() != 0, std::memory_order_relaxed);
    return k != 0;
}

bool start() {
    std::scoped_lock g(installLock);
    if (tried) return in;
    tried = true;
    game::onAttack(struck);
    world::onTick([](uintptr_t player) { self.store(player, std::memory_order_relaxed); }, "player events tick");
    uintptr_t fn = target();
    if (!fn) {
        logger::warn("player events: signature Player::handleEntityEvent missing, other players' pops and deaths stay unseen");
        return false;
    }
    if (!sigs::address("Player::handleEntityEvent")) logger::info("player events: found through the remote player's table");
    in = hook::install("Player::handleEntityEvent", reinterpret_cast<void*>(fn), detour, &original);
    if (in) logger::info("player events: hooked");
    return in;
}

bool hooked() { return in; }

void onPlayer(void (*listener)(const game::Ref&, int)) {
    for (auto& l : listeners) {
        void (*none)(const game::Ref&, int) = nullptr;
        if (l.compare_exchange_strong(none, listener)) return;
    }
}

bool fought(const game::Ref& who, unsigned ms) {
    ULONGLONG now = GetTickCount64();
    float at[3]{};
    // 0 not read yet, 1 read, -1 unreadable (a direct hit further on still counts)
    int placed = 0;
    // copied out first, so no lock is held while the game is read
    decltype(strikes) recent;
    {
        std::scoped_lock g(strikeLock);
        recent = strikes;
    }
    for (const auto& s : recent) {
        if (!s.when || now - s.when > ms) continue;
        if (!s.crystal) {
            if (s.who == who) return true;
            continue;
        }
        if (now - s.when > blastMs) continue;
        // the game is only read for a crystal hit in time, and only once
        if (!placed) placed = game::center(who, at) ? 1 : -1;
        if (placed < 0) continue;
        float dx = at[0] - s.at[0], dy = at[1] - s.at[1], dz = at[2] - s.at[2];
        if (dx * dx + dy * dy + dz * dz <= blastReach * blastReach) return true;
    }
    return false;
}

}
