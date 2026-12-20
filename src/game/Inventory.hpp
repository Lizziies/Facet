#pragma once

#include <array>
#include <cstdint>
#include <span>

// The local player's own 36 inventory slots, read where the game keeps them. Nothing is sent or changed. Every call
// here belongs on the game thread (world::onTick).
namespace inv {

constexpr int slotCount = 36;

struct Slots {
    // the first ItemStack, then slotCount of them `stride` bytes apart: the hotbar's nine, then the 27 above
    uintptr_t first = 0;
    int stride = 0;
    // the selected hotbar slot, 0 to 8
    int selected = -1;
};

// Finds the layout the first time (a few ticks, logged once) and says where the slots are now. `held` is the stack
// the game itself names as the one in the main hand, when it can be asked; it proves the layout.
bool slots(uintptr_t player, uintptr_t held, Slots& out);

// the layout is known
bool ready();

// the Item* of a stack, 0 for an empty one
uintptr_t item(uintptr_t stack);
// how many items a stack holds, 0 for an empty one, -1 while the count field is not known yet
int count(uintptr_t stack);

// the layout was searched for long enough and is not there on this game version
bool broken();

// The player's 36 slots and offhand added up by kind, a kind being what kindOf makes of an Item* (-1: not counted).
// Each slot's kind is kept, so a tick where nothing moved reads two pointers and a count per slot. Game thread only.
class Tally {
public:
    explicit Tally(int (*kindOf)(uintptr_t item)) : kindOf_(kindOf) {}
    // false while the slots or their count field are not known; `held` gets the selected slot's kind
    bool read(uintptr_t player, std::span<int> sums, int* held = nullptr);

private:
    int (*kindOf_)(uintptr_t);
    std::array<uintptr_t, slotCount + 1> item_{};
    std::array<int, slotCount + 1> kind_{};
    uintptr_t player_ = 0;
    unsigned long long readAt_ = 0;
};

}
