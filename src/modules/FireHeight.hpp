#pragma once

#include "Module.hpp"
#include "ui/Theme.hpp"

#include <atomic>

class FireHeight : public Module {
public:
    FireHeight();
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;
    void preview() override;

private:
    void sync();
    void screenSettings();
    void blockSettings();
    void applied() override { sync(); }

    std::atomic<bool> hide_{false};
    std::atomic<float> offsetY_{-0.35f};
    std::atomic<float> scale_{0.75f};
    std::atomic<int> opacity_{90};
    std::atomic<bool> customColor_{false};
    std::atomic<int> swatch_{0};
    theme::Own own_{330.f, 55.f, 100.f};

    std::atomic<bool> blocks_{true}, blocksHide_{false}, blocksTint_{false};
    std::atomic<int> blocksHeight_{50}, blocksSwatch_{0}, blocksStyle_{0};
    theme::Own blocksOwn_{200.f, 55.f, 100.f};
};
