#pragma once

#include "Module.hpp"

#include <atomic>

// Custom enchantment glint colour, intensity, opacity, rainbow speed and pulse shimmer via UniformBuffer::set.
class GlintColor : public Module {
public:
    GlintColor();
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;

private:
    void sync();
    void save();

    std::atomic<int> swatch_{0};
    std::atomic<bool> rainbow_{false};
    std::atomic<int> rainbowSpeed_{100};
    std::atomic<int> strength_{100};
    std::atomic<int> opacity_{100};
    std::atomic<bool> pulse_{false};
    std::atomic<int> pulseSpeed_{100};
    float hue_ = 338.f, sat_ = 55.f, val_ = 95.f;
};
