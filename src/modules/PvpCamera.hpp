#pragma once

#include "Module.hpp"

#include <atomic>

// How much the camera itself moves in a fight: the walking bob (the hand keeps its own), the tilt when hit, and the
// field of view while sprinting or drawing a bow, each from nothing to the game's own. Known as Minimal View Bobbing
// until 0.4.0, which stays its config key.
class PvpCamera final : public Module {
public:
    PvpCamera();
    bool available() const override;
    bool yields() const override;
    std::string yieldNote() const override;
    void readSettings() override;
    void mainChanged() override { sync(); }
    void onEnable() override;
    void onDisable() override;
    void drawSettings() override;
    void preview() override;

    // the part of the effect that is left, 1 while the module is off
    float walkLeft() const { return left(walk_); }
    float hurtLeft() const { return left(hurt_); }

private:
    float left(const std::atomic<int>& percent) const;
    void sync();
    void store();

    // per cent of the game's own
    std::atomic<int> walk_{0}, hurt_{0}, fast_{100}, bow_{100};
};
