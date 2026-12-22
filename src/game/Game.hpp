#pragma once

#include <cstdint>
#include <functional>

namespace game {

// an entity: the registry it belongs to and its id
struct Ref {
    uintptr_t registry = 0;
    uint32_t id = 0;
    bool operator==(const Ref&) const = default;
};

void init();
void shutdown();
bool attackHooked();

// every entity the player strikes, right after the game has sent the hit
void onAttack(std::function<void(const Ref&)> listener);

bool isCrystal(const Ref& e);
bool isPlayer(const Ref& e);
// the middle of the entity's box in world coordinates, also for a crystal Crystal Optimizer moved away
bool center(const Ref& e, float out[3]);
// the entity's box as it is now: lowest x, y, z, then highest x, y, z
bool box(const Ref& e, float out[6]);
// end crystals the player struck that the game still holds: they are moved out of sight and reach on this
// client only until the server removes them, or put back when it doesn't; game thread only (attack listeners)
bool hide(const Ref& e, int ms);
// any thread: the crystals are put back in the next player tick
void unhideAll();
int hiddenCount();

}
