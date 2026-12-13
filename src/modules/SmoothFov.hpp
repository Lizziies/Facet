#pragma once
#include "Module.hpp"

class SmoothFov final : public Module {
public:
    SmoothFov();
    bool available() const override;
    void drawSettings() override;
    void onEnable() override;
    void onDisable() override;
};
