#pragma once

#include "Module.hpp"

#include <atomic>

// Custom depth-tested 3D block selection outline rendered via Minecraft's native Tessellator and mSelectionBoxMaterial.
class BlockOutline : public Module {
public:
    BlockOutline();
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;

private:
    void sync();
    void save();

    std::atomic<int> swatch_{0}; // 0 = Facet Pink
    std::atomic<bool> rainbow_{false};
    std::atomic<bool> hideVanilla_{true};
    std::atomic<int> opacity_{90};
    std::atomic<int> thickness_{1}; // 1..3 nested passes
    float hue_ = 338.f, sat_ = 42.f, val_ = 95.f;
};
