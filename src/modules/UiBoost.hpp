#pragma once

#include "Module.hpp"

// Makes the game's JSON UI set up new elements with fewer copies, so a server UI that keeps building elements
// costs less frame time. What the UI shows stays exactly the same.
class UiBoost : public Module {
public:
    UiBoost();
    ~UiBoost() override;
    bool available() const override;
    bool startsEnabled() const override { return true; }
    bool inProfiles() const override { return false; }
    void drawSettings() override;
    void readSettings() override;
};

namespace uiboost {

// popup texts and tips built since the last call, for the playtest second line
unsigned takeBuilt();
// chat lines built since the last call, for the playtest second line
unsigned takeChat();

}
