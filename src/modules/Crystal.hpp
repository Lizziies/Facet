#pragma once

#include "Module.hpp"
#include "ui/Hud.hpp"

#include <atomic>
#include <deque>
#include <mutex>

class CrystalOptimizer : public Module {
public:
    CrystalOptimizer();
    bool available() const override;
    void drawSettings() override;
    void onDisable() override;

private:
    std::atomic<int> wait_{400};
    std::atomic<int> hits_{0};
};

class CrystalTempo : public Module {
public:
    CrystalTempo();
    bool available() const override;
    bool draws() const override { return true; }
    void onFrame(ImDrawList* draw) override;
    void drawSettings() override;

private:
    struct Counts {
        int now, best, total;
    };
    void hit();
    Counts counts();
    ImVec2 measure(const Counts& c) const;
    ImVec2 spot(ImVec2 size) const;
    void paint(ImDrawList* draw, ImVec2 at, const Counts& c, float alpha) const;
    std::mutex lock_;
    std::deque<double> times_;
    int best_ = 0;
    int total_ = 0;
    // where it sat before it could be moved in the editor: the top-left as a share of the screen
    ImVec2 old_{0.02f, 0.46f};
    hud::Place place_;
};
