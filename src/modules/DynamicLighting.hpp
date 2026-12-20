#pragma once

#include "Module.hpp"

#include <atomic>
#include <cstdint>

// Zero-FPS-cost held light-source brightness lift (no chunk rebuilds in Standard/Fancy graphics, so 1% lows stay untouched).
class DynamicLighting : public Module {
public:
    DynamicLighting();
    ~DynamicLighting() override;
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;

private:
    void tick(uintptr_t player);
    void save();

    std::atomic<int> strength_{100};
    std::atomic<int> fadeSpeed_{2}; // 0 Instant, 1 Fast, 2 Smooth, 3 Slow
    std::atomic<bool> offhand_{true};
    std::atomic<bool> srcTorches_{true};
    std::atomic<bool> srcBlocks_{true};
    std::atomic<bool> srcDim_{true};
    std::atomic<int> liveLight_{0};
    float curBoost_ = 0.f;
};
