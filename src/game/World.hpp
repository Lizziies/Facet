#pragma once

#include <cstdint>
#include <functional>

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

// the ItemStack in the player's main hand, or 0; game thread only
uintptr_t carriedItem(uintptr_t player);

// the value of one block state of a game Block (the anchor charge, ...), or -1 when the block has no such state
int state(uintptr_t block, int id);

}
