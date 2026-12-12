#pragma once

#include "Game.hpp"

#include <cstdint>
#include <string>

// Item names and entity references read from the game's own data. Nothing is sent or changed.
namespace equip {

game::Ref refOf(uintptr_t actor);

// "minecraft:totem_of_undying" for an Item*, empty when it can't be read
std::string itemId(uintptr_t item);

}
