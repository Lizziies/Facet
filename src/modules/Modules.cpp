#include "Anchor.hpp"
#include "Crosshair.hpp"
#include "Crystal.hpp"
#include "EnemyTotem.hpp"
#include "InstantSwitch.hpp"
#include "ItemGlow.hpp"
#include "Module.hpp"
#include "TotemPop.hpp"

#include <memory>

namespace modules {

static std::vector<std::unique_ptr<Module>> owned;
static std::vector<Module*> list;

void init() {
    owned.push_back(std::make_unique<CrystalOptimizer>());
    owned.push_back(std::make_unique<CrystalTempo>());
    owned.push_back(std::make_unique<AnchorCharge>());
    owned.push_back(std::make_unique<EnemyTotem>());
    auto warning = std::make_unique<OffhandWarning>();
    const auto& offhandWarning = *warning;
    owned.push_back(std::move(warning));
    owned.push_back(std::make_unique<InstantSwitch>());
    owned.push_back(std::make_unique<ItemGlow>(offhandWarning));
    owned.push_back(std::make_unique<Crosshair>());
    owned.push_back(std::make_unique<TotemPop>());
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
