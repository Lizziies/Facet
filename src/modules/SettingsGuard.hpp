#pragma once

#include "Module.hpp"

// Puts key bindings, video settings and resource packs back when Minecraft resets them on its own.
class SettingsGuard : public Module {
public:
    SettingsGuard();
    bool startsEnabled() const override { return true; }
    bool inProfiles() const override { return false; }
    bool hasSettings() const override { return false; }
    bool draws() const override;
    void onFrame(ImDrawList*) override;
    void onDisable() override;
    void drawSettings() override;
};

namespace settingsguard {

// on Facet's worker thread
void start();
bool stop();

}
