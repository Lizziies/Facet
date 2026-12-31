#include "BowSensitivity.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Camera.hpp"
#include "game/Equipment.hpp"
#include "game/Memory.hpp"
#include "game/World.hpp"
#include "hook/Input.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <string>

BowSensitivity::BowSensitivity()
    : Module("Bow Sensitivity",
             "Slows your mouse down while you aim a bow, so long shots stay steady. Letting go brings your normal speed back "
             "at once.") {
    present("Bow Sensitivity", "Combat", "bow", "A calmer aim with the bow.");
    world::onTick([this](uintptr_t player) { tick(player); }, "Bow Sensitivity tick");
}

BowSensitivity::~BowSensitivity() {
    input::setMouseScale(1, 1.f);
    camera::setBowScaling(false);
}

bool BowSensitivity::available() const { return world::blocksReadable(); }

void BowSensitivity::readSettings() {
    percent_ = std::clamp(setting("percent", 65), 15, 100);
    separate_ = setting("separateCrossbow", false);
    crossbowPercent_ = std::clamp(setting("crossbowPercent", percent_.load()), 15, 100);
    onlyWhileDrawing_ = setting("onlyDrawing", true);
    trident_ = setting("trident", false);
}

void BowSensitivity::onEnable() {}

void BowSensitivity::onDisable() {
    holdingBow_.store(false, std::memory_order_relaxed);
    input::setMouseScale(1, 1.f);
    camera::setBowScaling(false);
}

void BowSensitivity::tick(uintptr_t player) {
    if (!active() || !player || !input::gameMouse() || ui::capturing()) {
        if (holdingBow_.exchange(false, std::memory_order_relaxed)) {
            input::setMouseScale(1, 1.f);
            camera::setBowScaling(false);
        }
        return;
    }
    uintptr_t stack = world::carriedItem(player);
    int itemAt = sigs::cachedOffset<struct BowStackItem>("stack.item", 8);
    uintptr_t it = (stack && itemAt >= 0) ? mem::pointer(mem::pointer(stack + uintptr_t(itemAt))) : 0;
    bool isBow = false, crossbow = false;
    if (it) {
        std::string id = equip::itemId(it);
        crossbow = id == "minecraft:crossbow";
        isBow = id == "minecraft:bow" || crossbow || (trident_.load(std::memory_order_relaxed) && id == "minecraft:trident");
    }
    bool apply = isBow && (!onlyWhileDrawing_.load(std::memory_order_relaxed) || input::useButtonDown());
    holdingBow_.store(apply, std::memory_order_relaxed);
#ifdef FACET_SELFTEST
    static bool seenBow = false, seenAim = false;
    if (isBow && !seenBow) { seenBow = true; logger::info("bow sensitivity: bow detected"); }
    if (apply && !seenAim) { seenAim = true; logger::info("bow sensitivity: aiming detected"); }
#endif
    camera::setBowScaling(apply);
    const auto& amount = crossbow && separate_.load(std::memory_order_relaxed) ? crossbowPercent_ : percent_;
    input::setMouseScale(1, apply ? float(amount.load(std::memory_order_relaxed)) / 100.f : 1.f);
}

void BowSensitivity::drawSettings() {
    number("Sensitivity while aiming", percent_, "percent", 15, 100, "%d %%", "100 % leaves your mouse as it is.");
    flag("Another value for the crossbow", separate_, "separateCrossbow");
    if (separate_) number("Crossbow", crossbowPercent_, "crossbowPercent", 15, 100, "%d %%");
    flag("With the trident too", trident_, "trident");

    const theme::Aside more("More");
    flag("Only while drawing", onlyWhileDrawing_, "onlyDrawing", "Off slows the mouse as soon as the bow is in your hand.");
    if (active()) theme::live("Mouse", i18n::tr(camera::bowMotionSeen() ? "slowed down this session" : "waiting until you aim"));
}

static const i18n::Entry german[] = {
    {"Crossbow", "Armbrust"},
    {"A calmer aim with the bow.", "Ruhiger zielen mit dem Bogen."},
    {"Sensitivity while aiming", "Empfindlichkeit beim Zielen"},
    {"Slows your mouse down while you aim a bow, so long shots stay steady. Letting go brings your normal speed back at once.",
     "Macht deine Maus langsamer, während du mit dem Bogen zielst, damit weite Schüsse ruhig bleiben. Lässt du los, ist sie "
     "sofort wieder normal."},
    {"100 % leaves your mouse as it is.", "100 % lässt deine Maus, wie sie ist."},
    {"Another value for the crossbow", "Eigener Wert für die Armbrust"},
    {"With the trident too", "Auch mit dem Dreizack"},
    {"Only while drawing", "Nur beim Spannen"},
    {"Off slows the mouse as soon as the bow is in your hand.", "Aus bremst die Maus schon, sobald der Bogen in der Hand ist."},
    {"Mouse", "Maus"},
    {"slowed down this session", "in dieser Sitzung gebremst"},
    {"waiting until you aim", "wartet, bis du zielst"},
};
static const i18n::Table table(german);
