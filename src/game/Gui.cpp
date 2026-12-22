#include "Gui.hpp"
#include "ClientInstance.hpp"
#include "Memory.hpp"
#include "World.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "hook/Hook.hpp"
#include "sig/Sigs.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace gui {

namespace {

// Verified on 1.26.71.1:
//   GuiData::_calculateGuiScale (+0x1C411F0): float(GuiData*, const Vec2&, const Vec2&, const void*)
//   ClientInstance::refreshGuiScale (+0x7986F40) supplies both size arguments to the inner resize routine.
using CalcScaleFn = float (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
using UpdateScaleFn = void (*)(uintptr_t);

CalcScaleFn oCalcScale = nullptr;
UpdateScaleFn updateScaleFn = nullptr;
bool hooked = false;

std::atomic<bool> overrideOn{false};
std::atomic<float> customScaleVal{3.f};
std::atomic<bool> refreshPending{false};

float calcScaleDetour(uintptr_t self, uintptr_t screenSize, uintptr_t scale, uintptr_t options) {
    hook::Active hold;
    float vanilla = oCalcScale(self, screenSize, scale, options);
    if (!overrideOn.load(std::memory_order_relaxed)) return vanilla;
    float want = std::clamp(customScaleVal.load(std::memory_order_relaxed), 0.5f, 6.f);
    static std::atomic<bool> told{false};
    logger::once(told, "gui: the game asked for its scale and got {:.1f} instead of {:.1f}", want, vanilla);
    return want;
}

// refreshGuiScale is virtual, so the table of the object it runs on holds it (slot 54 on 1.26.71.1)
bool refreshes(uintptr_t client) {
    const uintptr_t table = mem::pointer(client);
    if (!mem::inImage(table)) return false;
    for (int i = 0; i < 96; i++)
        if (mem::pointer(table + uintptr_t(i) * 8) == reinterpret_cast<uintptr_t>(updateScaleFn)) return true;
    return false;
}

void tickRefresh(uintptr_t) {
    if (!hooked || !updateScaleFn || !refreshPending.exchange(false, std::memory_order_acq_rel)) return;
    uintptr_t ci = gameclient::get();
    if (!ci) { refreshPending.store(true); return; }
    guard::call("gui scale update", [&] {
        static std::atomic<bool> done{false}, wrong{false};
        if (!refreshes(ci)) {
            logger::once(wrong, "gui: the client object is not the one that sets the scale, it changes with the next window size");
            return;
        }
        updateScaleFn(ci);
        logger::once(done, "gui: scale changed in the running game");
    });
}

}

void init() {
    if (!sigs::exact()) return;
    uintptr_t calcAt = sigs::address("GuiData::_calculateGuiScale");
    uintptr_t updAt = sigs::address("ClientInstance::refreshGuiScale");
    if (!calcAt) {
        logger::warn("gui: GuiData::_calculateGuiScale missing, MC GUI Scale stays grey");
        return;
    }
    if (!hook::create("GuiData::_calculateGuiScale", reinterpret_cast<void*>(calcAt), calcScaleDetour, &oCalcScale)) return;
    updateScaleFn = reinterpret_cast<UpdateScaleFn>(updAt);
    hooked = true;
    if (updateScaleFn && world::hooked()) world::onTick(tickRefresh, "GUI scale tick");
    logger::info("gui: scale override hook created (live refresh {})", updateScaleFn != nullptr);
}

// The render context's screen data (ctx+0x10) points to GuiData at +0xa0. It is not the ClientInstance, which has a
// vtable there: taking it for one let the live refresh fault up to 0.4.0-rc3. The scale is at +0x5c and the inverse
// right behind it at +0x60, which makes a cheap check that the pointer is right.
float scale(uintptr_t ctx) {
    int screen = sigs::offset("uictx.screen"), guiOff = sigs::offset("screen.guiData"), at = sigs::offset("guiData.scale");
    if (screen < 0 || guiOff < 0 || at < 0) return 0.f;
    uintptr_t from = mem::pointer(ctx + screen);
    uintptr_t data = from ? mem::pointer(from + guiOff) : 0;
    if (!data) return 0.f;
    float s = mem::get<float>(data + at), inv = mem::get<float>(data + at + 4);
    if (!(s >= 0.5f && s <= 16.f) || !(std::fabs(s * inv - 1.f) <= 0.01f)) return 0.f;
    return s;
}

bool overrideAvailable() { return hooked; }

void setScaleOverride(bool on, float customScale) {
    bool prevOn = overrideOn.exchange(on, std::memory_order_acq_rel);
    float clamped = std::clamp(customScale, 0.5f, 6.f);
    float prevVal = customScaleVal.exchange(clamped, std::memory_order_relaxed);
    if (prevOn != on || (on && std::fabs(prevVal - clamped) > 0.001f)) refreshPending.store(true, std::memory_order_release);
}

}
