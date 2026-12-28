#pragma once

#include "Module.hpp"

#include <atomic>

// Changes the world field of view beyond Minecraft's vanilla 30..110 slider while keeping hand and UI passes at 70.
class FovChanger : public Module {
public:
    FovChanger();
    bool available() const override;
    bool yields() const override;
    std::string yieldNote() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void mainChanged() override { sync(); }
    void drawSettings() override;
    void preview() override;

private:
    void applied() override { sync(); }
    void sync();

    std::atomic<int> fov_{95};
    std::atomic<bool> keepDynamic_{true};
};
