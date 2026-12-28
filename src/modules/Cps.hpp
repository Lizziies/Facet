#pragma once

#include "Module.hpp"
#include "ui/Hud.hpp"
#include "ui/Readout.hpp"
#include "ui/Theme.hpp"

#include <atomic>

class CpsDisplay : public Module {
public:
    CpsDisplay();
    bool draws() const override { return place_.visible(); }
    void onEnable() override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void drawText() override;
    void drawSettings() override;
    void drawRare() override;
    void readSettings() override;

private:
    ImVec2 measure(const readout::Sheet& s) const;
    void example();
    void paint(ImDrawList* d, const readout::Sheet& s, ImVec2 at, ImVec2 size, float alpha) const;

    std::atomic<int> color_{0};
    std::atomic<int> buttons_{1};
    std::atomic<bool> label_{true};
    std::atomic<bool> best_{false};
    std::atomic<bool> flash_{true};
    std::atomic<bool> active_{false};
    std::atomic<int> flashMs_{300}, stay_{4};
    hud::Place place_{60, 200, hud::HasBoth, look::Boxes | look::Rows};
    theme::Own own_;
    readout::Layout layout_;

    // render thread only
    int left_ = 0, right_ = 0, top_ = 0;
    unsigned seen_ = 0;
    float lit_ = 0.f, shown_ = 0.f;
    double clickedAt_ = -100.0;
};
