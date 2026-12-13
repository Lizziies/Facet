#pragma once

#include "Game.hpp"

#include <cstdint>
#include <string>

// Item names, entity references and the local player's offhand, read from the game's own data. Nothing is sent or
// changed.
namespace equip {

enum class Hand { Unknown, Empty, Totem, Other };

game::Ref refOf(uintptr_t actor);

// "minecraft:totem_of_undying" for an Item*, empty when it can't be read
std::string itemId(uintptr_t item);

// checks the hand container layout once against the local player, which always has hand and armor slots; only call
// these two from world::onTick
bool ready(const game::Ref& self);
Hand offhand(const game::Ref& player);

}
