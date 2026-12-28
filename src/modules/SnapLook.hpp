#pragma once

#include "Module.hpp"

#include <atomic>

// Snaplook: while its key is held (or toggled on) the camera shows the player from the front or from behind, and goes
// back to the view before on release. The mouse turns the player as always; only the view changes.
class SnapLook : public Module {
public:
    SnapLook();
    ~SnapLook() override;
    bool available() const override;
    bool yields() const override;
    std::string yieldNote() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void mainChanged() override { syncKey(); }
    void drawSettings() override;
    int holdKey() const override { return key_; }

private:
    void syncKey();
    void applied() override { syncKey(); }
    void save();

    std::atomic<int> key_{'V'};
    std::atomic<bool> holdMode_{true};
    std::atomic<int> view_{0}; // 0 = third person front, 1 = third person back
};
