#pragma once

#include "Module.hpp"

#include <atomic>

// Crash-safe Display Changer:
// - Fullscreen resolution mode (CDS_FULLSCREEN) switches the monitor to any mode matching your current Hz and fills
//   the entire screen, with a 10-second Keep/Revert confirmation and automatic restore on Alt+Tab, disable, exit, or crash.
// - Window mode keeps desktop resolution untouched and resizes/centres a borderless or bordered window.
class DisplayChanger : public Module {
public:
    DisplayChanger();
    ~DisplayChanger() override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;

private:
    void apply();
    void restore();
    void save();

    std::atomic<bool> fullscreen_{true};
    std::atomic<bool> borderless_{true};
    std::atomic<bool> reapplyFocus_{true};
    std::atomic<bool> showAllModes_{false};
    std::atomic<int> selectedW_{0};
    std::atomic<int> selectedH_{0};
    std::atomic<int> monitor_{-1};
};
