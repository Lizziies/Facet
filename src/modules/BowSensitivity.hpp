#pragma once

#include "Module.hpp"

#include <atomic>
#include <cstdint>

// Smoothly lowers mouse sensitivity while drawing a bow (fractional-remainder accumulator so high-Hz mice stay smooth).
class BowSensitivity : public Module {
public:
    BowSensitivity();
    ~BowSensitivity() override;
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;

private:
    void tick(uintptr_t player);

    std::atomic<int> percent_{65}, crossbowPercent_{65};
    std::atomic<bool> separate_{false}, trident_{false};
    std::atomic<bool> onlyWhileDrawing_{true};
    std::atomic<bool> holdingBow_{false};
};
