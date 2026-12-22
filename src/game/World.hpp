#pragma once

#include <cstdint>
#include <functional>
#include <string_view>

namespace world {

struct BlockPos {
    int x = 0, y = 0, z = 0;
    bool operator==(const BlockPos&) const = default;
};

void init();
bool hooked();
// the tick hook is in and sigs.json has an entry for exactly this game version, so blockAt may call game virtuals
bool blocksReadable();

// local player ticks so far, for the frame log
unsigned long long ticks();
// the thread the local player ticks on, 0 before the first tick
unsigned long tickThread();
// the logical processor of the latest tick, group << 8 | number
unsigned tickProcessor();

// once per tick of the local player, on the game thread; `who` names it in the minute's cost line
void onTick(std::function<void(uintptr_t player)> listener, const char* who);

// what the crosshair is on (hit.type: 0 a block, 1 an entity in reach), or -1; only call it from onTick
int hitType(uintptr_t player);

// The game Block under the crosshair, or 0. It asks the player's BlockSource, so only call it from onTick.
uintptr_t targetBlock(uintptr_t player, BlockPos& pos);

// the game Block at pos in the player's dimension, or 0; game thread only
uintptr_t blockAt(uintptr_t player, const BlockPos& pos);

// Puts a game Block at pos in the player's own copy of the world, nothing goes to the server; game thread only.
// The game relights the blocks around it and draws the chunks again.
bool setBlock(uintptr_t player, const BlockPos& pos, uintptr_t block);

// the BlockLegacy (the block type) of a game Block, or 0
uintptr_t typeOf(uintptr_t block);
// the default Block of a block type, or 0
uintptr_t defaultBlock(uintptr_t type);
// Looks the block types up by their full names ("minecraft:air") in the game's block type registry and writes each
// one to types (0 when missing). Returns how many it found. Walks the whole registry, so call it once and keep them.
int findTypes(const std::string_view* names, int count, uintptr_t* types);

// the player's Dimension and Level, to notice a new world or dimension
uintptr_t dimensionOf(uintptr_t player);
uintptr_t levelOf(uintptr_t player);

// the ItemStack in the player's main hand, or 0; game thread only
uintptr_t carriedItem(uintptr_t player);

// the value of one block state of a game Block (the anchor charge, ...), or -1 when the block has no such state
int state(uintptr_t block, int id);

}
