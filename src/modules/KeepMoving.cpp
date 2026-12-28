#include "KeepMoving.hpp"
#include "core/GameKeys.hpp"
#include "core/Lang.hpp"
#include "core/Locale.hpp"
#include "core/Log.hpp"
#include "game/Equipment.hpp"
#include "game/Game.hpp"
#include "game/World.hpp"
#include "hook/Input.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <cmath>
#include <string>

KeepMoving::KeepMoving()
    : Module("Keep Moving",
             "Hold a movement key while you close your inventory, the chat or the pause screen and you walk on at once. "
             "Without it, Minecraft waits until you press the key again.") {
    present("Keep Moving", "Combat", "walk", "Walk on at once after a menu.");
    world::onTick([this](uintptr_t player) { tick(player); }, "Keep Moving tick");
}

KeepMoving::~KeepMoving() { input::setKeepMoving(false, 0, true, true); }

void KeepMoving::sync() { input::setKeepMoving(enabled(), unsigned(waitMs_.load()), jump_, modifiers_); }

void KeepMoving::readSettings() {
    waitMs_ = std::clamp(setting("wait", 20), 0, 150);
    jump_ = setting("jump", true);
    modifiers_ = setting("modifiers", true);
    sync();
}

void KeepMoving::onEnable() { sync(); }
void KeepMoving::onDisable() { input::setKeepMoving(false, 0, true, true); }

void KeepMoving::work() {
    static ULONGLONG next = 0;
    const ULONGLONG now = GetTickCount64();
    if (!enabled() || now < next) return;
    next = now + 3000;
    if (auto options = locale::newestOptions(); !options.empty()) gamekeys::refresh(options);
}

// Looks for the player's first steps after the keys were given back. Without any the game was not listening yet, and
// they are given back once more.
void KeepMoving::tick(uintptr_t player) {
    if (!enabled()) return;
    const unsigned long long at = input::keysResumedAt();
    if (at != seen_) {
        seen_ = at;
        waiting_ = input::walkingKeysHeld();
        placed_ = false;
    }
    if (!waiting_) return;
    const unsigned long long since = GetTickCount64() - at;
    float middle[3];
    if (since > 600 || !input::walkingKeysHeld() || !game::center(equip::refOf(player), middle)) {
        waiting_ = again_ = false;
        return;
    }
    const float step = placed_ ? std::hypot(middle[0] - x_, middle[2] - z_) : 0.f;
    x_ = middle[0];
    z_ = middle[2];
    placed_ = true;
    if (step > 0.03f) {
        tookMs_.store(int(since), std::memory_order_relaxed);
        static std::atomic<bool> told{false};
        logger::once(told, "keep moving: walking again {} ms after the keys were given back{}", since, again_ ? ", on the second try" : "");
        waiting_ = again_ = false;
    } else if (since >= 200) {
        waiting_ = false;
        if (std::exchange(again_, !again_)) return;
        static std::atomic<bool> told{false};
        logger::once(told, "keep moving: no step {} ms after the keys were given back, trying once more", since);
        input::resumeKeysAgain();
    }
}

void KeepMoving::drawSettings() {
    theme::hint("Forward, back, left and right always go on. Facet never presses a key your finger isn't on.");
    flag("Sprint and sneak", modifiers_, "modifiers");
    flag("Jump", jump_, "jump");

    const theme::Aside more("More");
    number("Wait after the screen closed", waitMs_, "wait", 0, 150, "%d ms", "Raise this if you sometimes still have to press a key again.");
    const int took = tookMs_;
    theme::live("Your first step last time", took < 0 ? i18n::tr("not yet") : i18n::fmt("after {} ms", took));
}

static const i18n::Entry german[] = {
    {"Walk on at once after a menu.", "Nach Menüs sofort weiterlaufen."},
    {"Jump", "Springen"},
    {"Sprint and sneak", "Sprinten und Schleichen"},
    {"Wait after the screen closed", "Warten, nachdem er zu ist"},
    {"Your first step last time", "Dein erster Schritt zuletzt"},
    {"not yet", "noch keiner"},
    {"after {} ms", "nach {} ms"},
    {"Hold a movement key while you close your inventory, the chat or the pause screen and you walk on at once. Without it, "
     "Minecraft waits until you press the key again.",
     "Halte eine Lauftaste, während du Inventar, Chat oder Pausemenü schließt, und du läufst sofort weiter. Ohne das Modul "
     "wartet Minecraft, bis du die Taste neu drückst."},
    {"Forward, back, left and right always go on. Facet never presses a key your finger isn't on.",
     "Vor, zurück, links und rechts laufen immer weiter. Facet drückt nie eine Taste, auf der dein Finger nicht liegt."},
    {"Raise this if you sometimes still have to press a key again.",
     "Stell es höher, falls du eine Taste manchmal doch neu drücken musst."},
};
static const i18n::Table table(german);
