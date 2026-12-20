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
// the ItemStack in the player's offhand slot, or 0; only after ready()
uintptr_t offhandStack(const game::Ref& player);
// the ItemStack in armor slot 0..3 (0 helmet, 1 chest, 2 legs, 3 boots), or 0; only after ready()
uintptr_t armorStack(const game::Ref& player, int slot);
// the vtable every ItemStack starts with, as ready() found it in the hand slots; 0 before
uintptr_t stackTable();

struct Durability {
    int current = 0;
    int max = 0;
    bool valid = false;
};
// reads remaining/max durability of an armor or tool ItemStack from its CompoundTag "Damage" entry; safe on any stack
Durability durability(uintptr_t stack);

}
