#pragma once

#include "Module.hpp"

#include <atomic>

// Custom first-person held item offset, scale, rotation and optional item FOV via ItemInHandRenderer::renderItem.
class ViewModel : public Module {
public:
    ViewModel();
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;

private:
    void sync();
    void save();

    std::atomic<float> x_{0.f}, y_{-0.08f}, z_{-0.10f};
    std::atomic<float> scale_{0.90f};
    std::atomic<float> rotX_{0.f}, rotY_{0.f}, rotZ_{0.f};
    std::atomic<bool> third_{false};
    std::atomic<float> thirdX_{0.f}, thirdY_{0.f}, thirdZ_{0.f}, thirdScale_{1.f};
    std::atomic<float> thirdPitch_{0.f}, thirdYaw_{0.f}, thirdRoll_{0.f};
    std::atomic<int> itemFov_{70};
};
