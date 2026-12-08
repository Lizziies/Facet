#pragma once

#include "Game.hpp"

#include <cstdint>
#include <string>
#include <vector>

// What players hold in their hands, read from the game's own entity data: the same item the client draws in a
// player's offhand. Nothing is sent or changed.
namespace equip {

enum class Hand { Unknown, Empty, Totem, Other };

struct Player {
    game::Ref ref;
    float distance = 0.f;
};

game::Ref refOf(uintptr_t actor);

// "minecraft:totem_of_undying" for an Item*, empty when it can't be read
std::string itemId(uintptr_t item);

// the entity under the crosshair when it is a player in reach; only call it from world::onTick
game::Ref targetPlayer(uintptr_t localPlayer);

// players other than `self` within `range` blocks, nearest first
std::vector<Player> playersNear(const game::Ref& self, float range);

// checks the hand container layout once against the local player, which always has hand and armor slots
bool ready(const game::Ref& self);
Hand offhand(const game::Ref& player);

// false once the hand container could not be found, so the modules that read it go grey
bool usable();

}
