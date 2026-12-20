#pragma once

#include "Module.hpp"

#include <atomic>

// Dropped-item flat physics orientation. Uses a fixed-size zero-allocation pose table (DroppedItems.hpp).
class ItemPhysics : public Module {
public:
    ItemPhysics();
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;

private:
    void sync();
    void save();

    std::atomic<int> spin_{100};
    std::atomic<int> tiltDeg_{90};
    std::atomic<float> groundY_{-0.14f};
    std::atomic<int> scale_{100};
    std::atomic<bool> randomYaw_{true};
};
