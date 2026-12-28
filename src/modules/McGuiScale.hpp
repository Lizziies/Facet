#pragma once

#include "Module.hpp"

#include <atomic>

// Overrides Minecraft's internal GUI scale (hotbar, inventory, HUD) smoothly in 0.25x increments via GuiData::_calculateGuiScale.
class McGuiScale : public Module {
public:
    McGuiScale();
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;
    void preview() override;

private:
    void sync();

    std::atomic<float> scale_{2.f};
};
