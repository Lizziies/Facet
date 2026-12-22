#include "Anchor.hpp"
#include "ArmorHud.hpp"
#include "BlockHit.hpp"
#include "BlockOutline.hpp"
#include "BowSensitivity.hpp"
#include "CleanChat.hpp"
#include "Cps.hpp"
#include "Crosshair.hpp"
#include "Crystal.hpp"
#include "DisplayChanger.hpp"
#include "DurabilityWarn.hpp"
#include "DynamicLighting.hpp"
#include "FasterInventory.hpp"
#include "FightStats.hpp"
#include "FireHeight.hpp"
#include "FovChanger.hpp"
#include "Fps.hpp"
#include "FreeLook.hpp"
#include "SnapLook.hpp"
#include "Fullbright.hpp"
#include "GlintColor.hpp"
#include "Hitbox.hpp"
#include "HurtColor.hpp"
#include "InstantSwitch.hpp"
#include "InventoryHud.hpp"
#include "ItemCounter.hpp"
#include "ItemGlow.hpp"
#include "ItemPhysics.hpp"
#include "Keystrokes.hpp"
#include "KillEffects.hpp"
#include "McGuiScale.hpp"
#include "MinimalBobbing.hpp"
#include "Module.hpp"
#include "ModuleList.hpp"
#include "MotionBlur.hpp"
#include "Nametag.hpp"
#include "NullMovement.hpp"
#include "Ping.hpp"
#include "PopSound.hpp"
#include "Saturation.hpp"
#include "SettingsGuard.hpp"
#include "SmoothFov.hpp"
#include "TotemLock.hpp"
#include "TotemPop.hpp"
#include "UiBoost.hpp"
#include "ViewModel.hpp"
#include "Zoom.hpp"
#include "core/Cost.hpp"
#include "core/Guard.hpp"

#include <imgui_internal.h>
#include <windows.h>

#include <atomic>
#include <memory>
#include <vector>

namespace modules {

static std::vector<std::unique_ptr<Module>> owned;
static std::vector<Module*> list;
static std::atomic<bool> anyPending{false};

void init() {
    // Crystal
    owned.push_back(std::make_unique<CrystalOptimizer>());
    owned.push_back(std::make_unique<AnchorCharge>());
    owned.push_back(std::make_unique<ItemCounter>());
    owned.push_back(std::make_unique<InstantSwitch>());

    // Totem
    owned.push_back(std::make_unique<ItemGlow>());
    owned.push_back(std::make_unique<TotemLock>());
    owned.push_back(std::make_unique<TotemPop>());
    owned.push_back(std::make_unique<PopSound>());

    // Combat
    owned.push_back(std::make_unique<Hitbox>());
    owned.push_back(std::make_unique<HurtColor>());
    owned.push_back(std::make_unique<BowSensitivity>());
    owned.push_back(std::make_unique<BlockHit>());
    owned.push_back(std::make_unique<NullMovement>());
    owned.push_back(std::make_unique<KillEffects>());
    owned.push_back(std::make_unique<FightStats>());

    // Visual
    owned.push_back(std::make_unique<FovChanger>());
    owned.push_back(std::make_unique<Zoom>());
    owned.push_back(std::make_unique<FreeLook>());
    owned.push_back(std::make_unique<SnapLook>());
    owned.push_back(std::make_unique<SmoothFov>());
    owned.push_back(std::make_unique<MinimalBobbing>());
    owned.push_back(std::make_unique<Crosshair>());
    owned.push_back(std::make_unique<Fullbright>());
    owned.push_back(std::make_unique<FireHeight>());
    owned.push_back(std::make_unique<ViewModel>());
    owned.push_back(std::make_unique<BlockOutline>());
    owned.push_back(std::make_unique<GlintColor>());
    owned.push_back(std::make_unique<DynamicLighting>());
    owned.push_back(std::make_unique<ItemPhysics>());
    owned.push_back(std::make_unique<Nametag>());
    owned.push_back(std::make_unique<MotionBlur>());
    owned.push_back(std::make_unique<Saturation>());

    // HUD
    owned.push_back(std::make_unique<Keystrokes>());
    owned.push_back(std::make_unique<CleanChat>());
    owned.push_back(std::make_unique<ArmorHud>());
    owned.push_back(std::make_unique<DurabilityWarn>());
    owned.push_back(std::make_unique<InventoryHud>());
    owned.push_back(std::make_unique<FpsDisplay>());
    owned.push_back(std::make_unique<CpsDisplay>());
    owned.push_back(std::make_unique<PingDisplay>());
    owned.push_back(std::make_unique<ModuleList>());

    // Utility
    owned.push_back(std::make_unique<McGuiScale>());
    owned.push_back(std::make_unique<DisplayChanger>());
    owned.push_back(std::make_unique<FasterInventory>());
    owned.push_back(std::make_unique<UiBoost>());
    owned.push_back(std::make_unique<SettingsGuard>());

    for (auto& m : owned) {
        m->loadConfig();
        list.push_back(m.get());
    }
}

std::vector<Module*>& all() { return list; }

void frame(ImDrawList* draw, const Module* skip) {
    for (auto* m : list) {
        if (m == skip || !m->active()) continue;
        LARGE_INTEGER a, b;
        QueryPerformanceCounter(&a);
        // a module that faults loses its own display, not the menu and every other display with it
        ImGuiErrorRecoveryState stacks;
        ImGui::ErrorRecoveryStoreState(&stacks);
        const int clips = draw->_ClipRectStack.Size;
        if (!guard::call(m->drawing, m->name().c_str(), [&] { m->onFrame(draw); })) {
            ImGui::ErrorRecoveryTryToRecoverState(&stacks);
            while (draw->_ClipRectStack.Size > clips) draw->PopClipRect();
        }
        QueryPerformanceCounter(&b);
        cost::add(m->name().c_str(), b.QuadPart - a.QuadPart);
    }
}

void work() {
    for (auto* m : list) guard::call(m->working, m->name().c_str(), [&] { m->work(); });
}

void mainChanged() {
    for (auto* m : list) guard::call(m->working, m->name().c_str(), [&] { m->mainChanged(); });
}

bool anyDraws() {
    for (auto* m : list)
        if (m->active() && m->draws()) return true;
    return false;
}

void shutdown() {
    for (auto* m : list)
        if (m->enabled()) m->onDisable();
}

void requestToggle(size_t index) {
    if (index >= list.size()) return;
    list[index]->flipTogglePending();
    anyPending.store(true, std::memory_order_release);
}

bool togglesPending() { return anyPending.load(std::memory_order_acquire); }

std::vector<Module*> applyToggles() {
    std::vector<Module*> done;
    if (!anyPending.exchange(false, std::memory_order_acq_rel)) return done;
    for (auto* m : list) {
        if (!m->takeTogglePending()) continue;
        if (!m->available() || m->yields()) continue;
        m->setEnabled(!m->enabled());
        done.push_back(m);
    }
    return done;
}

}
