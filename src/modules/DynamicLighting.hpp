#pragma once

#include "Module.hpp"
#include "game/World.hpp"

#include <windows.h>

#include <array>
#include <atomic>
#include <cstdint>

// A held light lights the blocks around the player: an invisible light block of the item's level follows the
// player's head in this client's copy of the world only.
class DynamicLighting : public Module {
public:
    DynamicLighting();
    bool available() const override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;

private:
    struct Placed {
        bool on = false;
        world::BlockPos pos;
        uintptr_t light = 0, before = 0, dimension = 0, level = 0;
    };

    void tick(uintptr_t player);
    int wanted(uintptr_t player);
    bool resolve(uintptr_t level);
    void takeBack(uintptr_t player);
    void save();

    std::atomic<bool> ownLevel_{true};
    std::atomic<int> level_{12};
    std::atomic<int> pace_{1};
    std::atomic<bool> offhand_{true};
    std::atomic<bool> srcTorches_{true};
    std::atomic<bool> srcBlocks_{true};
    std::atomic<bool> srcDim_{true};
    std::atomic<int> liveLight_{0};
    std::atomic<bool> lit_{false};
    std::atomic<bool> missing_{false};
    std::atomic<bool> closing_{false};

    // game thread only
    Placed placed_;
    uintptr_t resolvedFor_ = 0;
    uintptr_t air_ = 0;
    std::array<uintptr_t, 16> lights_{};
    ULONGLONG moved_ = 0;
    ULONGLONG failedUntil_ = 0;
};
