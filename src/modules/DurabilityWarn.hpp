#pragma once

#include "Module.hpp"
#include "SoundChoice.hpp"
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
    void onEnable() override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void readSettings() override;
    void drawSettings() override;
    void drawRare() override;
    bool displayFirst() const override { return false; }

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
    struct Sizes {
        look::Type title, count;
        std::string top, sub;
        float icon, padX, padY, gap, between;
    };
    Sizes sizes(float k, const Alert& a) const;
    ImVec2 measure(float k) const;
    static ImVec2 room(const Sizes& z);
    ImVec2 spot(ImVec2 size) const;
    void paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample) const;
    void paintAlert(ImDrawList* d, ImVec2 at, float k, float alpha, const Alert& a) const;

    mutable std::mutex alertLock_;
    Alert alert_{};
    uint64_t lastChimeAt_ = 0, news_ = 0;
    std::atomic<bool> alertActive_{false};
    std::atomic<uint64_t> newsAt_{0};

    std::atomic<int> threshold_{20};
    std::atomic<bool> checkArmor_{true};
    std::atomic<bool> checkHand_{true}, checkOffhand_{true};
    std::atomic<int> repeat_{0}, stay_{0}, detail_{0}, critical_{10};
    std::atomic<bool> icon_{true}, name_{true};
    std::atomic<uint64_t> seenAt_{0};
    SoundChoice chime_{"alert", "bell", 60, 100};
    std::atomic<bool> sound_{true}, pulse_{true};
    hud::Place place_{70, 180, hud::HasBoth};
};
