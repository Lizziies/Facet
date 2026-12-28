#pragma once

#include "Module.hpp"

#include <atomic>

// FreeLook: third person while held or toggled; the mouse turns the camera as usual while the player keeps its rotation,
// so the server sees no turn. Default key F in standalone mode; yields when another main client runs.
class FreeLook : public Module {
public:
    FreeLook();
    ~FreeLook() override;
    bool available() const override;
    bool yields() const override;
    std::string yieldNote() const override;
    void work() override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void mainChanged() override { syncKey(); }
    void drawSettings() override;
    int holdKey() const override { return key_; }

private:
    void syncKey();
    void syncState(bool active);
    bool refuses() const;
    void applied() override { syncKey(); }
    void save();

    std::atomic<int> key_{'F'};
    std::atomic<bool> holdMode_{true};
    std::atomic<int> viewMode_{0}; // 0 = 3rd Person Back, 1 = 3rd Person Front
    std::atomic<bool> invertX_{false};
    std::atomic<bool> invertY_{false};
    std::atomic<int> sens_{100};
    bool forbidden_ = false;
};
