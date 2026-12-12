#pragma once

#include "Module.hpp"

#include <atomic>

// In the inventory and every other game screen, a plain click on a totem does nothing; only Shift+click moves it.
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

    bool right() const { return right_; }

private:
    void save();

    std::atomic<bool> right_{true};
    std::atomic<bool> flash_{true};
};

namespace totemlock {

struct Rect {
    float x, y, w, h, px;
};

// true while the module wants to know where totems sit: it is on and a game screen is open
bool listening();
// a totem slot the game just drew, in overlay pixels
void seen(const Rect& r);

}
