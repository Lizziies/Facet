#pragma once

#include "Module.hpp"

#include <atomic>
#include <cstdint>

// While a game screen shows totems, only Shift+click moves items: a totem always (into an empty offhand first), and
// once the offhand holds a totem, crossbows and XP bottles too, and crystals, anchors, glowstone and obsidian from the
// inventory into the hotbar.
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

private:
    void tick(uintptr_t player);
    void save();

    std::atomic<bool> flash_{true};
};

namespace totemlock {

struct Rect {
    float x, y, w, h, px;
};

// true while the module wants to know where totems sit: it is on and a game screen is open
bool listening();
// an item slot the game just drew, in overlay pixels, with its Item* (0 when empty) and Item Highlight's kind
void seen(const Rect& r, uintptr_t item, int glowKind);

}
