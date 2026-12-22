#pragma once

#include "Module.hpp"
#include "ui/Hud.hpp"
#include "ui/Readout.hpp"
#include "ui/Theme.hpp"

#include <windows.h>

#include <array>
#include <atomic>

class FpsDisplay : public Module {
public:
    FpsDisplay();
    bool draws() const override { return place_.visible(); }
    void onEnable() override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void drawSettings() override;
    void readSettings() override;

private:
    ImVec2 measure(float k) const;
    ImVec2 spot(ImVec2 size) const;
    void paint(ImDrawList* d, ImVec2 at, float k, float alpha, ImVec2 size);
    void update();

    std::atomic<int> style_{0};
    std::atomic<int> color_{0};
    std::atomic<int> target_{144};
    std::atomic<int> pace_{1};
    std::atomic<bool> label_{true};
    std::atomic<bool> frameTime_{false};
    std::atomic<bool> lows_{false};
    std::atomic<int> windowSeconds_{3}, spikePercent_{200};
    std::atomic<bool> graph_{false};
    hud::Place place_{60, 200};
    theme::Own own_;
    readout::Layout layout_{readout::After};

    // the time between the last frames in ms, newest at next_ - 1; render thread only
    std::array<float, 2048> frames_{};
    size_t next_ = 0, filled_ = 0;
    LARGE_INTEGER last_{};
    unsigned present_ = 0;
    double sinceUpdate_ = 0.0;
    int framesSince_ = 0;
    int fps_ = 0, low_ = 0;
    float ms_ = 0.f;
};
