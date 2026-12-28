#pragma once

#include "Module.hpp"

#include <atomic>

// Skips the hand going down and back up when the held item changes, so the new item shows the moment you switch.
class InstantSwitch : public Module {
public:
    InstantSwitch();
    bool available() const override;
    void drawSettings() override;
    void readSettings() override;

    bool mainHand() const { return main_; }
    bool offhand() const { return off_; }
    float dip() const { return float(dip_) / 100.f; }

private:
    std::atomic<bool> main_{true};
    std::atomic<bool> off_{true};
    std::atomic<int> dip_{0};
};
