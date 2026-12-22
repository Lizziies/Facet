#pragma once

#include "Module.hpp"

#include <atomic>

// Boosts Minecraft's live gamma option for clear visibility in caves and night fights; restores original gamma cleanly.
class Fullbright : public Module {
public:
    Fullbright();
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;

private:
    void sync();
    void save();

    std::atomic<float> gamma_{10.f};
    std::atomic<int> fadeMode_{1}; // 0 Instant, 1 Fast (180 ms), 2 Smooth (450 ms)
};
