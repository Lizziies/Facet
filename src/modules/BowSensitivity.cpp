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
             "Scales your mouse sensitivity down while aiming a bow for steady long-range shots. Uses sub-pixel "
             "remainder accumulation so 1000 Hz+ mice never lose micro-movements.") {
    present("Bow Sensitivity", "Combat", "bow", "Lower mouse sensitivity while aiming a bow.");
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
    int itemAt = sigs::offset("stack.item", 8);
    uintptr_t it = (stack && itemAt >= 0) ? mem::pointer(mem::pointer(stack + uintptr_t(itemAt))) : 0;
    bool isBow = false, crossbow = false;
    if (it) {
        std::string id = equip::itemId(it);
        crossbow = id == "minecraft:crossbow";
        isBow = id == "minecraft:bow" || crossbow;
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
    if (active()) theme::hint(percent_.load() == 100 && (!separate_ || crossbowPercent_ == 100) ? "100% leaves sensitivity unchanged." :
        camera::bowMotionSeen() ? "Mouse movement scaled this session." : "Waiting for movement while aiming.");
    int p = percent_;
    if (theme::slider("Sensitivity while aiming", &p, 15, 100, "%d %%")) {
        percent_ = p;
        settings()["percent"] = p;
        saved();
    }
    theme::tooltip("Scales mouse sensitivity while aiming a bow (and crossbow unless separated below).");
    bool separate = separate_;
    if (theme::toggleRow("Separate crossbow sensitivity", separate)) {
        separate_ = !separate;
        settings()["separateCrossbow"] = !separate;
        saved();
    }
    theme::tooltip("Use a different mouse sensitivity multiplier while aiming a crossbow.");
    int crossbow = crossbowPercent_;
    if (separate_ && theme::slider("Crossbow", &crossbow, 15, 100, "%d %%")) {
        crossbowPercent_ = crossbow;
        settings()["crossbowPercent"] = crossbow;
        saved();
    }
    if (separate_) theme::tooltip("Mouse sensitivity multiplier used only while aiming a crossbow.");
    bool draw = onlyWhileDrawing_;
    if (theme::toggleRow("Only while drawing (holding RMB)", draw)) {
        onlyWhileDrawing_ = !draw;
        settings()["onlyDrawing"] = !draw;
        saved();
    }
    theme::tooltip("When off, sensitivity scales whenever a bow or crossbow is held in your hand.");
    theme::hint("Applies to both bows and crossbows and resets the instant you release or switch slots.");
}

static const i18n::Entry german[] = {
    {"Separate crossbow sensitivity", "Eigene Empfindlichkeit für Armbrust"},
    {"Crossbow", "Armbrust"},
    {"Scales mouse sensitivity while aiming a bow (and crossbow unless separated below).",
     "Skaliert die Mausempfindlichkeit beim Zielen mit dem Bogen (und Armbrust, falls unten nicht getrennt)."},
    {"Use a different mouse sensitivity multiplier while aiming a crossbow.",
     "Nutzt beim Zielen mit der Armbrust eine eigene Empfindlichkeit."},
    {"Mouse sensitivity multiplier used only while aiming a crossbow.",
     "Mausempfindlichkeit speziell beim Zielen mit der Armbrust."},
    {"When off, sensitivity scales whenever a bow or crossbow is held in your hand.",
     "Wenn aus, greift die Skalierung schon, sobald ein Bogen oder eine Armbrust in der Hand liegt."},
    {"100% leaves sensitivity unchanged.", "Bei 100 % bleibt die Empfindlichkeit gleich."},
    {"Mouse movement scaled this session.", "Mausbewegung in dieser Sitzung skaliert."},
    {"Waiting for movement while aiming.", "Warte auf Mausbewegung beim Zielen."},
    {"Lower mouse sensitivity while aiming a bow.", "Verringert die Mausempfindlichkeit beim Zielen mit dem Bogen."},
    {"Scales your mouse sensitivity down while aiming a bow for steady long-range shots. Uses sub-pixel "
     "remainder accumulation so 1000 Hz+ mice never lose micro-movements.",
     "Senkt deine Mausempfindlichkeit beim Zielen mit dem Bogen für ruhige Treffer. Nutzt Subpixel-Restwert-Speicherung, "
     "damit auch bei 1000-Hz-Mäusen keine feinen Bewegungen verloren gehen."},
    {"Sensitivity while aiming", "Empfindlichkeit beim Zielen"},
    {"Only while drawing (holding RMB)", "Nur beim Spannen (Rechtsklick gehalten)"},
    {"Applies to both bows and crossbows and resets the instant you release or switch slots.",
     "Gilt für Bogen und Armbrust und setzt sich beim Loslassen oder Slot-Wechsel sofort zurück."},
};
static const i18n::Table table(german);
