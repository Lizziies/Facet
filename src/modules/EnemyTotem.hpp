#pragma once

#include "Module.hpp"
#include "ui/Hud.hpp"

#include <windows.h>

#include <atomic>

// Whether the player you fight holds a totem in their offhand, as a small pill above the crosshair. The player
// under the crosshair counts first, otherwise the nearest one in range.
class EnemyTotem : public Module {
public:
    EnemyTotem();
    bool available() const override;
    bool draws() const override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void drawSettings() override;

private:
    struct Snap {
        int state = -1;
        uint32_t target = 0;
    };

    void tick(uintptr_t player);
    Snap current() const;
    float scale() const;
    ImVec2 spot(ImVec2 size) const;
    ImVec2 measure(float k, bool totem) const;
    void paint(ImDrawList* draw, ImVec2 at, float k, bool totem, float alpha, float flash) const;

    // packed (targetId << 32) | uint32_t(state + 1) so target and state never tear across threads
    std::atomic<uint64_t> snap_{0};
    std::atomic<ULONGLONG> seen_{0};
    std::atomic<bool> nearest_{true};
    std::atomic<int> range_{8};
    std::atomic<int> size_{100};
    std::atomic<int> gap_{40};
    uint32_t shownTarget_ = 0;
    bool logged_ = false;
    float fade_ = 0.f;
    float flash_ = 0.f;
    int shown_ = -1;
    hud::Place place_;
};

// Warns once your own totem is gone from the offhand, until the next one is in.
class OffhandWarning : public Module {
public:
    OffhandWarning();
    bool available() const override;
    bool draws() const override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void drawSettings() override;

private:
    void tick(uintptr_t player);
    bool active() const;
    float scale() const;
    ImVec2 spot(ImVec2 size) const;
    ImVec2 measure(float k) const;
    void paint(ImDrawList* draw, ImVec2 at, float k, float alpha, float pulse) const;
    void learnSlot();
    void paintSlot(ImDrawList* draw, float alpha, float pulse) const;

    // the offhand slot's item in GUI units, from the bottom centre of the screen
    struct Slot {
        float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
        bool known() const { return w > 0.f; }
    };

    std::atomic<bool> warn_{false};
    std::atomic<bool> totemIn_{false};
    std::atomic<ULONGLONG> seen_{0};
    std::atomic<bool> light_{true};
    Slot slot_;
    ULONGLONG learnedAt_ = 0;
    std::atomic<ULONGLONG> since_{0};
    std::atomic<bool> always_{false};
    std::atomic<int> size_{100};
    bool hadTotem_ = false;
    float fade_ = 0.f;
    hud::Place place_;
};
