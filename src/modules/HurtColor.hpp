#pragma once

#include "Module.hpp"
#include "ui/Theme.hpp"

#include <atomic>

// Custom entity hurt flash tint replacing the HitColor (Princess Hit Color) texture pack directly in-engine.
class HurtColor : public Module {
public:
    HurtColor();
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;
    void preview() override;

private:
    ImVec4 color() const;
    void applied() override { sync(); }
    void sync();

    std::atomic<int> swatch_{0};
    std::atomic<bool> rainbow_{false};
    std::atomic<int> speed_{100};
    std::atomic<int> opacity_{80};
    std::atomic<int> target_{0};
    theme::Own own_;
};
