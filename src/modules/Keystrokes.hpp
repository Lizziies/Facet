#pragma once

#include "Module.hpp"
#include "ui/Hud.hpp"

#include <array>
#include <atomic>

// On-screen WASD, Spacebar and LMB/RMB (with optional live CPS) indicator driven by lock-free live input state.
class Keystrokes : public Module {
public:
    Keystrokes();
    bool draws() const override { return place_.visible(); }
    void onEnable() override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void readSettings() override;
    void drawSettings() override;

private:
    ImVec2 measure(float k) const;
    ImVec2 spot(ImVec2 size) const;
    void paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample);

    std::atomic<bool> mouse_{true};
    std::atomic<bool> cps_{true};
    std::atomic<bool> space_{true};
    std::atomic<int> style_{0}; // 0 = Glass, 1 = Minimal
    std::atomic<int> keyFade_{160}, clickFade_{300};
    std::array<unsigned, 2> lastPress_{};
    std::array<float, 7> lit_{}; // W, A, S, D, LMB, RMB, Space
    hud::Place place_{60, 180};
};
