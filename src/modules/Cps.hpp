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
    void drawSettings() override;
    void readSettings() override;

private:
    ImVec2 measure(float k) const;
    ImVec2 spot(ImVec2 size) const;
    void paint(ImDrawList* d, ImVec2 at, float k, float alpha, ImVec2 size);

    std::atomic<int> style_{0};
    std::atomic<int> color_{0};
    std::atomic<int> buttons_{1};
    std::atomic<bool> label_{true};
    std::atomic<bool> best_{false};
    std::atomic<bool> flash_{true};
    std::atomic<int> flashMs_{300};
    hud::Place place_{60, 200};
    theme::Own own_;
    readout::Layout layout_{readout::After};

    // render thread only
    int left_ = 0, right_ = 0, top_ = 0;
    unsigned seen_ = 0;
    float lit_ = 0.f;
};
