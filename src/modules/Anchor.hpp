#pragma once

#include "Module.hpp"
#include "game/World.hpp"
#include "ui/Hud.hpp"

#include <windows.h>

#include <atomic>

class AnchorCharge : public Module {
public:
    AnchorCharge();
    bool available() const override;
    bool draws() const override;
    void onFrame(ImDrawList* draw) override;
    void drawTop() override;
    void drawText() override;
    void drawSettings() override;
    void drawRare() override;
    bool displayFirst() const override { return false; }
    void preview() override;
    void readSettings() override;
    void onDisable() override;

private:
    void tick(uintptr_t player);
    bool stray(uintptr_t player, uintptr_t block, int charge) const;
    int current() const;
    ImVec2 spot(ImVec2 size) const;
    ImVec2 measure(float k) const;
    void paint(ImDrawList* draw, ImVec2 at, float k, float fill, int charge, float alpha, float danger) const;

    std::atomic<int> charge_{-1};
    std::atomic<ULONGLONG> seen_{0};
    std::atomic<int> gap_{34};
    std::atomic<bool> warn_{true};
    std::atomic<int> blast_{6};
    std::atomic<bool> close_{false};
    std::atomic<bool> guard_{false};
    std::atomic<bool> bar_{true}, digits_{true}, hideEmpty_{false}, glow_{true}, says_{true};
    std::atomic<int> color_{0}, fullColor_{0};
    theme::Own own_, fullOwn_;
    bool logged_ = false;
    bool holdLogged_ = false;
    float fade_ = 0.f;
    float fill_ = 0.f;
    float danger_ = 0.f;
    int last_ = 0;
    float demoFill_ = 0.f;
    hud::Place place_{60, 200, hud::HasNumbers};
};
