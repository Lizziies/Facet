#pragma once

#include "Module.hpp"

#include <atomic>
#include <cstdint>

// Inventory Lock (config key "Totem Lock" preserved for seamless migration):
// Three independent safety locks in one module:
//  1. Drop Lock: prevents accidental Q/drop key presses in gameplay and inventory screens.
//  2. Container Hotbar & Hover Lock: replaces the InventoryL resource pack by blocking hotbar keys 1-9
//     and accidental non-Shift container hover swaps while keeping Shift+click intact.
//  3. Clutch Lock: the original Totem Lock. When totems are visible, only Shift+click moves items, offhand totem first.
class TotemLock : public Module {
public:
    TotemLock();
    ~TotemLock() override;
    bool available() const override;
    bool draws() const override;
    void onEnable() override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void drawSettings() override;
    void readSettings() override;

private:
    void tick(uintptr_t player);
    void syncInput();
    void save();

    std::atomic<bool> dropLock_{false};
    std::atomic<int> dropKey_{'Q'}, dropWhat_{0};
    std::atomic<bool> hotbarLock_{false};
    std::atomic<bool> clutchLock_{true};
    std::atomic<bool> flash_{true};
};

namespace totemlock {

struct Rect {
    float x, y, w, h, px;
};

// true while Inventory Lock wants live slot bounds from InventoryItemRenderer::render
bool listening();
// an item slot the game just drew, in overlay pixels, with its Item* (0 when empty) and Item Highlight's kind
void seen(const Rect& r, uintptr_t item, int glowKind);

}
