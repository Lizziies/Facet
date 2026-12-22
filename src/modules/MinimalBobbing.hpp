#pragma once

#include "Module.hpp"

#include <atomic>

// Keeps the camera still while the game's View Bobbing is on; the hand in first person keeps its bob. It can also
// drop the camera's hurt shake and keep the field of view steady while sprinting or drawing a bow.
class MinimalBobbing final : public Module {
public:
    MinimalBobbing();
    bool available() const override;
    bool yields() const override;
    std::string yieldNote() const override;
    void readSettings() override;
    void mainChanged() override { sync(); }
    void onEnable() override;
    void onDisable() override;
    void drawSettings() override;

    bool hurtOff() const { return hurtOff_.load(std::memory_order_relaxed); }

private:
    void sync();

    std::atomic<bool> hurtOff_{true};
    std::atomic<bool> steadyFov_{false};
};
