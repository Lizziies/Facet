#pragma once

#include "Module.hpp"
#include "ui/Hud.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

// Alerts you with an on-screen banner (and optional gentle cue) when any worn armor piece or held tool drops below a threshold.
class DurabilityWarn : public Module {
public:
    DurabilityWarn();
    bool available() const override;
    bool draws() const override;
    void onFrame(ImDrawList* draw) override;
    void readSettings() override;
    void drawSettings() override;

private:
    struct Alert {
        std::string itemId;
        std::string label;
        int current = 0;
        int max = 0;
        int percent = 100;
        bool active = false;
    };

    void tick(uintptr_t player);
    Alert shown() const;
    ImVec2 measure(float k) const;
    ImVec2 spot(ImVec2 size) const;
    void paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample) const;
    void save();

    mutable std::mutex alertLock_;
    Alert alert_{};
    std::string lastAlertedId_;
    uint64_t lastChimeAt_ = 0;

    std::atomic<int> threshold_{20};
    std::atomic<bool> checkArmor_{true};
    std::atomic<bool> checkHand_{true};
    std::atomic<bool> sound_{true};
    hud::Place place_{70, 180, hud::HasBoth};
};
