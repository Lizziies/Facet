#pragma once

#include "Module.hpp"
#include "ui/Theme.hpp"

#include <atomic>

// Purely visual, depth-tested Java F3+B entity hitboxes rendered through Minecraft's own Tessellator + selection material.
// Never acts as wallhack/ESP and never modifies entity hitboxes or reach.
class Hitbox : public Module {
public:
    Hitbox();
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;
    void preview() override;

private:
    void sync();
    void applied() override { sync(); }
    void save();

    std::atomic<bool> players_{true};
    std::atomic<bool> crystals_{true};
    std::atomic<bool> mobs_{true};
    std::atomic<bool> items_{false};
    std::atomic<bool> followItems_{true};
    std::atomic<bool> self_{false};
    std::atomic<bool> hideInvisible_{true};
    std::atomic<bool> hurtFlash_{false};
    std::atomic<bool> eyeLine_{true};
    std::atomic<bool> lookVector_{true};
    std::atomic<float> lookLength_{2.0f};
    std::atomic<bool> rainbow_{false};
    std::atomic<int> rainbowSpeed_{100};
    std::atomic<int> color_{0};
    std::atomic<int> eyeColor_{6}; 
    std::atomic<int> lookColor_{4};
    std::atomic<int> opacity_{90};
    std::atomic<int> maxDist_{48}, thickness_{1}, fill_{0};
    std::atomic<bool> kinds_{false};
    int kindPick_[4]{1, 4, 5, 3};
    theme::Own kindOwn_[4];
    unsigned kindRgb(int kind) const;
    theme::Own own_{330.f, 45.f, 100.f}, eyeOwn_, lookOwn_;
};
