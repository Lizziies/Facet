#pragma once

#include "Module.hpp"
#include "net/Ping.hpp"
#include "ui/Hud.hpp"
#include "ui/Readout.hpp"
#include "ui/Theme.hpp"

#include <atomic>

class PingDisplay : public Module {
public:
    PingDisplay();
    bool draws() const override;
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void drawText() override;
    void drawSettings() override;
    void drawRare() override;
    void readSettings() override;

private:
    ImVec2 measure(const readout::Sheet& s) const;
    int graphSpot(const readout::Sheet& s) const;
    void example();
    void paint(ImDrawList* d, const readout::Sheet& s, ImVec2 at, ImVec2 size, float alpha) const;
    void curve(ImDrawList* d, const readout::Sheet& s, const look::Box& box, float alpha) const;
    void read();
    ImU32 colorOf(int ms) const;

    std::atomic<int> color_{2};
    std::atomic<int> good_{60};
    std::atomic<bool> label_{true};
    std::atomic<bool> always_{false};
    std::atomic<bool> jitter_{false};
    std::atomic<bool> loss_{false};
    std::atomic<bool> graph_{false};
    std::atomic<int> graphAt_{-1};
    std::atomic<bool> flash_{true};
    std::atomic<int> flashMs_{600};
    hud::Place place_{60, 200, hud::HasBoth, look::Boxes | look::Rows};
    theme::Own own_;
    readout::Layout layout_;

    // render thread only
    int ms_ = -1;
    float jitterMs_ = -1.f, lossPct_ = -1.f, lit_ = 0.f;
    float history_[ping::historySize]{};
    double readAt_ = -10.0;
};
