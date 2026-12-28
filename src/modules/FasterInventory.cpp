#include "FasterInventory.hpp"
#include "core/Lang.hpp"
#include "game/Options.hpp"
#include "hook/Input.hpp"
#include "ui/Theme.hpp"

#include <cstdio>
#include <string>

FasterInventory::FasterInventory()
    : Module("Faster Inventory",
             "Turns off the short animations of Minecraft's screens and tips, so your inventory opens at once. Switched off, "
             "your own settings come back.") {
    present("Faster Inventory", "Utility", "fastinv", "Menus open without the animation.");
}

FasterInventory::~FasterInventory() {
    if (enabled()) {
        gameopts::leaveScreenAnimations();
        gameopts::leaveGameTipsAnimation();
    }
}

bool FasterInventory::available() const { return gameopts::screenAnimAvailable(); }

void FasterInventory::sync() {
    if (!active()) {
        gameopts::leaveScreenAnimations();
        gameopts::leaveGameTipsAnimation();
        return;
    }
    if (disableScreenAnim_.load()) gameopts::wantScreenAnimations(false);
    else gameopts::leaveScreenAnimations();
    if (disableTipAnim_.load() && gameopts::gameTipsAnimAvailable()) gameopts::wantGameTipsAnimation(false);
    else gameopts::leaveGameTipsAnimation();
}

void FasterInventory::readSettings() {
    disableScreenAnim_ = setting("disableScreenAnim", true);
    disableTipAnim_ = setting("disableTipAnim", true);
    sync();
}

void FasterInventory::onEnable() { sync(); }
void FasterInventory::onDisable() { sync(); }

void FasterInventory::drawSettings() {
    flag("Disable screen transitions", disableScreenAnim_, "disableScreenAnim");
    if (settable(gameopts::gameTipsAnimAvailable())) flag("Disable game-tip animations", disableTipAnim_, "disableTipAnim");

    auto st = gameopts::screenAnimStatus();
    std::string animState;
    if (st.screenNow < 0) animState = i18n::tr("Waiting for world");
    else if (active() && disableScreenAnim_.load()) {
        if (st.screenOrig == 0) animState = i18n::tr("Already off in Minecraft settings");
        else if (st.screenNow == 0) animState = i18n::tr("Off (disabled live by Facet)");
        else animState = i18n::tr("Waiting for game tick");
    } else {
        animState = st.screenNow == 0 ? i18n::tr("Off (Minecraft setting)") : i18n::tr("On (Minecraft setting)");
    }
    theme::live("Screen animations", animState, st.screenNow == 0 ? theme::good(1.f) : 0);

    int openMs = input::lastInventoryOpenMs();
    if (openMs >= 0) {
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "%d ms", openMs);
        theme::live("Last inventory open (E)", buf, theme::accent2(1.f));
    } else {
        theme::live("Last inventory open (E)", i18n::tr("Press E in a world to measure"));
    }

    theme::hint("With Screen Animations already off in Minecraft's video settings, there is nothing left to speed up. Chests on a server still wait for the server.");
}

static const i18n::Entry german[] = {
    {"Menus open without the animation.", "Menüs öffnen ohne Animation."},
    {"Disable screen transitions", "Bildschirm-Übergänge abschalten"},
    {"Disable game-tip animations", "Spieltipp-Animationen abschalten"},
    {"Screen animations", "Bildschirm-Animationen"},
    {"Waiting for world", "Wartet auf Welt"},
    {"Already off in Minecraft settings", "War in Minecraft schon aus"},
    {"Off (disabled live by Facet)", "Aus (live durch Facet abgeschaltet)"},
    {"Waiting for game tick", "Wartet auf Spiel-Tick"},
    {"Off (Minecraft setting)", "Aus (Minecraft-Einstellung)"},
    {"On (Minecraft setting)", "An (Minecraft-Einstellung)"},
    {"Last inventory open (E)", "Letztes Inventar-Öffnen (E)"},
    {"Press E in a world to measure", "Im Spiel E drücken zum Messen"},
    {"Turns off the short animations of Minecraft's screens and tips, so your inventory opens at once. Switched off, your own "
     "settings come back.",
     "Schaltet die kurzen Animationen von Minecrafts Bildschirmen und Tipps aus, damit dein Inventar sofort offen ist. Beim "
     "Ausschalten kommen deine eigenen Einstellungen zurück."},
    {"With Screen Animations already off in Minecraft's video settings, there is nothing left to speed up. Chests on a server "
     "still wait for the server.",
     "Sind die Bildschirm-Animationen in Minecrafts Videoeinstellungen schon aus, gibt es nichts mehr zu beschleunigen. "
     "Truhen auf einem Server warten weiter auf den Server."},
};
static const i18n::Table table(german);
