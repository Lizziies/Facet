#pragma once

#include "Module.hpp"

#include <atomic>

// Lean single-pass DX11 post-processing motion blur (shares one fullscreen pass with Saturation).
// Off by default with a performance note; zero GPU cost when disabled.
class MotionBlur : public Module {
public:
    MotionBlur();
    ~MotionBlur() override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;
    void preview() override;

private:
    void sync();
    void applied() override { sync(); }

    std::atomic<int> strength_{25};
    std::atomic<int> maxTrail_{72};     // 35..78 %
    std::atomic<int> centerClear_{0};   // 0..100 % keeps crosshair centre sharp
    std::atomic<bool> pauseInUi_{true};
};
