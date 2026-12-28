#pragma once

#include "Module.hpp"

#include <atomic>

// Strictly client-side UI animation control: disables Minecraft's screen transition animations (OptionID 488)
// and optional game-tip popup animations (OptionID 522). Never changes server ping or network packets.
class FasterInventory : public Module {
public:
    FasterInventory();
    ~FasterInventory() override;
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;

private:
    void sync();
    void applied() override { sync(); }

    std::atomic<bool> disableScreenAnim_{true};
    std::atomic<bool> disableTipAnim_{true};
};
