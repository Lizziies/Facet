#pragma once
#include "Module.hpp"

class SmoothFov final : public Module {
public:
    SmoothFov();
    bool available() const override;
    bool yields() const override;
    std::string yieldNote() const override;
    void drawSettings() override;
    void readSettings() override;
    void mainChanged() override;
    void applied() override { mainChanged(); }
    void onEnable() override;
    void onDisable() override;
};
