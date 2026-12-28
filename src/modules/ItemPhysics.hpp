#pragma once

#include "Module.hpp"

#include <atomic>

// Dropped-item flat physics orientation. Uses a fixed-size zero-allocation pose table (DroppedItems.hpp).
class ItemPhysics : public Module {
public:
    ItemPhysics();
    bool available() const override;
    bool yields() const override;
    std::string yieldNote() const override;
    void work() override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;
    void preview() override;

private:
    void sync();
    void applied() override { sync(); }

    int answer_ = 0;
    std::atomic<int> spin_{100};
    std::atomic<int> tiltDeg_{90};
    std::atomic<float> lift_{0.f};
    std::atomic<int> scale_{100};
    std::atomic<bool> randomYaw_{true};
};
