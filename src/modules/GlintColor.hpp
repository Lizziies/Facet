#pragma once

#include "Module.hpp"
#include "ui/Theme.hpp"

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
    void preview() override;

private:
    ImVec4 color() const;
    void sync();
    void applied() override { sync(); }

    std::atomic<int> swatch_{0};
    std::atomic<bool> rainbow_{false};
    std::atomic<int> rainbowSpeed_{100};
    std::atomic<int> strength_{100};
    std::atomic<int> opacity_{100};
    std::atomic<bool> pulse_{false};
    std::atomic<int> pulseSpeed_{100};
    theme::Own own_;
};
