#pragma once

#include "Module.hpp"

#include <atomic>

class CrystalOptimizer : public Module {
public:
    CrystalOptimizer();
    bool available() const override;
    void drawSettings() override;
    void readSettings() override;
    void onDisable() override;

private:
    int limit() const;

    std::atomic<bool> auto_{true};
    std::atomic<int> wait_{400};
    std::atomic<int> hits_{0};
};
