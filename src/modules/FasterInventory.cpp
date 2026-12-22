#include "FasterInventory.hpp"
#include "core/Lang.hpp"
#include "game/Options.hpp"
#include "hook/Input.hpp"
#include "ui/Theme.hpp"

#include <cstdio>
#include <string>

FasterInventory::FasterInventory()
    : Module("Faster Inventory",
             "Turns off Minecraft's client-side screen transition and game-tip animations live and restores your "
             "previous settings when disabled. If Screen Animations are already off in Minecraft Video Settings, you "
             "will not see an extra speedup; server chests always wait for server ping and are never altered.") {
    present("Faster Inventory", "Utility", "fastinv", "Disables client-side screen and tip animations cleanly.");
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

void FasterInventory::save() {
    auto& s = settings();
    s["disableScreenAnim"] = disableScreenAnim_.load();
    s["disableTipAnim"] = disableTipAnim_.load();
    saved();
    sync();
}

void FasterInventory::drawSettings() {
    bool sa = disableScreenAnim_;
    if (theme::toggleRow("Disable screen transitions", sa)) {
        disableScreenAnim_ = !sa;
        save();
    }
    theme::tooltip("Turns off Minecraft's own Screen Animations setting while the module is on.");

    if (gameopts::gameTipsAnimAvailable()) {
        bool ta = disableTipAnim_;
        if (theme::toggleRow("Disable game-tip animations", ta)) {
            disableTipAnim_ = !ta;
            save();
        }
        theme::tooltip("Shows the game's tip pop-ups without their animation.");
    }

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
    theme::stat("Screen animations", animState, st.screenNow == 0 ? theme::good(1.f) : 0);

    int openMs = input::lastInventoryOpenMs();
    if (openMs >= 0) {
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "%d ms", openMs);
        theme::stat("Last inventory open (E)", buf, theme::accent2(1.f));
    } else {
        theme::stat("Last inventory open (E)", i18n::tr("Press E in a world to measure"));
    }

    theme::hint("If Screen Animations are already off in Minecraft, your inventory opens within a few frames and there is nothing left to speed up. Chests on a server also wait for the server, which Facet never touches.");
}

static const i18n::Entry german[] = {
    {"Disables client-side screen and tip animations cleanly.", "Schaltet clientseitige Menü- und Tipp-Animationen ab."},
    {"Turns off Minecraft's client-side screen transition and game-tip animations live and restores your "
     "previous settings when disabled. If Screen Animations are already off in Minecraft Video Settings, you "
     "will not see an extra speedup; server chests always wait for server ping and are never altered.",
     "Schaltet Minecrafts clientseitige Bildschirm- und Tipp-Animationen live aus und stellt deine vorigen Werte "
     "beim Ausschalten wieder her. Wenn Bildschirm-Animationen in Minecraft ohnehin aus sind, ändert sich nichts "
     "zusätzlich; Kisten auf Servern warten immer auf den Server-Ping."},
    {"Disable screen transitions", "Bildschirm-Übergänge abschalten"},
    {"Turns off Minecraft's own Screen Animations setting while the module is on.",
     "Schaltet Minecrafts eigene Einstellung „Bildschirm-Animationen“ aus, solange das Modul an ist."},
    {"Disable game-tip animations", "Spieltipp-Animationen abschalten"},
    {"Shows the game's tip pop-ups without their animation.",
     "Zeigt die Spieltipps ohne ihre Animation."},
    {"Live status", "Live-Status"},
    {"Screen animations", "Bildschirm-Animationen"},
    {"Waiting for world", "Wartet auf Welt"},
    {"Already off in Minecraft settings", "War in Minecraft schon aus"},
    {"Off (disabled live by Facet)", "Aus (live durch Facet abgeschaltet)"},
    {"Waiting for game tick", "Wartet auf Spiel-Tick"},
    {"Off (Minecraft setting)", "Aus (Minecraft-Einstellung)"},
    {"On (Minecraft setting)", "An (Minecraft-Einstellung)"},
    {"Last inventory open (E)", "Letztes Inventar-Öffnen (E)"},
    {"Press E in a world to measure", "Im Spiel E drücken zum Messen"},
    {"If Screen Animations are already off in Minecraft, your inventory opens within a few frames and there is nothing left to speed up. Chests on a server also wait for the server, which Facet never touches.",
     "Sind die Bildschirm-Animationen in Minecraft schon aus, öffnet sich dein Inventar in wenigen Frames und es gibt nichts mehr zu beschleunigen. Kisten auf einem Server warten zusätzlich auf den Server, daran ändert Facet nichts."},
};
static const i18n::Table table(german);
