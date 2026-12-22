#pragma once

#include "Module.hpp"

#include <atomic>

// Custom entity hurt flash tint replacing the HitColor (Princess Hit Color) texture pack directly in-engine.
class HurtColor : public Module {
public:
    HurtColor();
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;

private:
    void sync();
    void save();

    std::atomic<int> swatch_{0}; // 0 = Princess Pink Strong (#F850F8, matches HitColor pack)
    std::atomic<bool> rainbow_{false};
    std::atomic<int> opacity_{80};
    std::atomic<int> target_{0}; // 0 = All, 1 = Enemies only, 2 = Only me
    float hue_ = 300.f, sat_ = 68.f, val_ = 97.f;
};
