#pragma once

#include "Module.hpp"

#include <atomic>

// Purely visual 1.7-style sword guard / block-hit hand animation while holding RMB with a sword. Zero packets.
class BlockHit : public Module {
public:
    BlockHit();
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;
    void preview() override;

private:
    void applied() override { sync(); }
    void sync();

    std::atomic<int> duration_{120};
    std::atomic<bool> third_{true};
    std::atomic<float> height_{0.f};
    std::atomic<float> boost_{1.f};
    std::atomic<bool> hideCrosshair_{false}, axes_{false};
    std::atomic<float> side_{0.f};
};
