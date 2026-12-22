#pragma once

#include "Module.hpp"

#include <atomic>

// Controls entity nametag rendering: own nametag in third person, hide, background & text colour, opacity and scale.
class Nametag : public Module {
public:
    Nametag();
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;

private:
    void sync();
    void save();

    std::atomic<bool> showOwn_{true};
    std::atomic<bool> hide_{false};
    std::atomic<bool> background_{true};
    std::atomic<int> bgOpacity_{25};
    std::atomic<int> scalePct_{100};
    std::atomic<bool> customBg_{false};
    std::atomic<int> bgSwatch_{0};
    std::atomic<bool> customText_{false};
    std::atomic<int> textSwatch_{0};
};
