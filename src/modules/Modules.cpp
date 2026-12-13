#include "Anchor.hpp"
#include "Crosshair.hpp"
#include "Crystal.hpp"
#include "InstantSwitch.hpp"
#include "SmoothFov.hpp"
#include "ItemGlow.hpp"
#include "Module.hpp"
#include "SettingsGuard.hpp"
#include "TotemLock.hpp"
#include "TotemPop.hpp"
#include "UiBoost.hpp"

#include <memory>

namespace modules {

static std::vector<std::unique_ptr<Module>> owned;
static std::vector<Module*> list;

void init() {
    owned.push_back(std::make_unique<CrystalOptimizer>());
    owned.push_back(std::make_unique<AnchorCharge>());
    owned.push_back(std::make_unique<InstantSwitch>());
    owned.push_back(std::make_unique<ItemGlow>());
    owned.push_back(std::make_unique<SmoothFov>());
    owned.push_back(std::make_unique<TotemLock>());
    owned.push_back(std::make_unique<Crosshair>());
    owned.push_back(std::make_unique<TotemPop>());
    owned.push_back(std::make_unique<UiBoost>());
    owned.push_back(std::make_unique<SettingsGuard>());
    for (auto& m : owned) {
        m->loadConfig();
        list.push_back(m.get());
    }
}

std::vector<Module*>& all() { return list; }

void frame(ImDrawList* draw) {
    for (auto* m : list)
        if (m->enabled() && m->available()) m->onFrame(draw);
}

bool anyDraws() {
    for (auto* m : list)
        if (m->enabled() && m->available() && m->draws()) return true;
    return false;
}

void shutdown() {
    for (auto* m : list)
        if (m->enabled()) m->onDisable();
}

}
