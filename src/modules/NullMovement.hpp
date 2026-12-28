#pragma once

#include "Module.hpp"

#include <atomic>

// Client-side SOCD (Snap Tap / Null Movement): resolves simultaneous opposing movement keys cleanly.
// Off by default with a server-rules warning.
class NullMovement : public Module {
public:
    NullMovement();
    ~NullMovement() override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;

private:
    void applied() override { sync(); }
    void sync();

    std::atomic<bool> includeAd_{true};
    std::atomic<bool> includeWs_{false};
    std::atomic<int> mode_{0}; // 0 Last key wins, 1 Neutral (stop)
    std::atomic<bool> pauseSneak_{false};
};
