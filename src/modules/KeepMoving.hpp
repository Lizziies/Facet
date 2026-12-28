#pragma once

#include "Module.hpp"

#include <atomic>

class KeepMoving : public Module {
public:
    KeepMoving();
    ~KeepMoving() override;
    void onEnable() override;
    void onDisable() override;
    void drawSettings() override;
    void readSettings() override;
    void work() override;

private:
    void applied() override { sync(); }
    void sync();
    void tick(uintptr_t player);

    std::atomic<int> waitMs_{20};
    std::atomic<bool> jump_{true}, modifiers_{true};
    // -1 until the player walked on after a screen
    std::atomic<int> tookMs_{-1};

    // game thread: the last time the keys were given back, and whether the player moves since
    unsigned long long seen_ = 0;
    bool waiting_ = false, again_ = false, placed_ = false;
    float x_ = 0.f, z_ = 0.f;
};
