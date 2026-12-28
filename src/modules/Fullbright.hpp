#pragma once

#include "Module.hpp"

#include <atomic>

class Fullbright : public Module {
public:
    Fullbright();
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;
    void preview() override;

private:
    void sync();
    void applied() override { sync(); }

    std::atomic<float> gamma_{10.f};
    std::atomic<int> fadeMode_{1};
};
