#include "ItemPhysics.hpp"
#include "core/Lang.hpp"
#include "game/RenderHooks.hpp"
#include "ui/Theme.hpp"

#include <algorithm>

ItemPhysics::ItemPhysics()
    : Module("Item Physics",
             "Lays dropped items flat on the ground instead of hovering and spinning in mid-air. Uses a fixed-size "
             "pose table with zero ongoing allocations.") {
    present("Item Physics", "Visual", "physics", "Dropped items rest flat on the ground instead of floating.");
}

bool ItemPhysics::available() const { return renderhooks::itemPhysicsAvailable(); }

void ItemPhysics::sync() {
    renderhooks::setItemPhysics(active(), float(spin_.load()) / 100.f, float(tiltDeg_.load()), groundY_.load(),
                                float(scale_.load()) / 100.f, randomYaw_.load());
}

void ItemPhysics::readSettings() {
    spin_ = std::clamp(setting("spin", 100), 0, 200);
    tiltDeg_ = std::clamp(setting("tiltDeg", 90), 0, 90);
    groundY_ = std::clamp(setting("groundY", -0.14f), -0.25f, 0.10f);
    scale_ = std::clamp(setting("scale", 100), 60, 150);
    randomYaw_ = setting("randomYaw", true);
    sync();
}

void ItemPhysics::onEnable() { sync(); }
void ItemPhysics::onDisable() { renderhooks::setItemPhysics(false, 1.f); }

void ItemPhysics::save() {
    auto& s = settings();
    s["spin"] = spin_.load();
    s["tiltDeg"] = tiltDeg_.load();
    s["groundY"] = groundY_.load();
    s["scale"] = scale_.load();
    s["randomYaw"] = randomYaw_.load();
    saved();
    sync();
}

void ItemPhysics::drawSettings() {
    int sp = spin_, tilt = tiltDeg_, sc = scale_;
    float gy = groundY_;
    bool changed = false;

    if (theme::slider("Tumble speed", &sp, 0, 200, "%d %%", true)) changed = true;
    theme::tooltip("How fast items spin while flying through the air before landing (0 % disables air tumble).");

    if (theme::slider("Rest angle", &tilt, 0, 90, "%d °", true)) changed = true;
    theme::tooltip("Final angle on the ground: 90 ° lies completely flat, smaller values tilt slightly upward.");

    if (theme::sliderf("Ground height", &gy, -0.25f, 0.10f, 0.01f, -0.14f, "%+.2f")) changed = true;
    theme::tooltip("Adjusts how low resting items sit on blocks or slabs.");

    if (theme::slider("Item size", &sc, 60, 150, "%d %%", true)) changed = true;
    theme::tooltip("Scales dropped items on the ground without changing your held item.");

    if (changed) {
        spin_ = sp;
        tiltDeg_ = tilt;
        groundY_ = gy;
        scale_ = sc;
        save();
    }

    bool ry = randomYaw_;
    if (theme::toggleRow("Random resting direction", ry)) {
        randomYaw_ = !ry;
        save();
    }
    theme::tooltip("Gives each dropped item a natural random facing angle instead of aligning them all the same way.");

}

static const i18n::Entry german[] = {
    {"Dropped items rest flat on the ground instead of floating.", "Fallengelassene Items liegen flach auf dem Boden."},
    {"Lays dropped items flat on the ground instead of hovering and spinning in mid-air. Uses a fixed-size "
     "pose table with zero ongoing allocations.",
     "Legt fallengelassene Items flach auf den Boden statt in der Luft zu schweben. Nutzt eine feste Tabelle "
     "ohne laufenden Speicherverbrauch."},
    {"Tumble speed", "Drehgeschwindigkeit in der Luft"},
    {"How fast items spin while flying through the air before landing (0 % disables air tumble).",
     "Wie schnell sich Items im Flug vor der Landung drehen (0 % schaltet die Luft-Drehung aus)."},
    {"Rest angle", "Auflagewinkel"},
    {"Final angle on the ground: 90 ° lies completely flat, smaller values tilt slightly upward.",
     "Endwinkel am Boden: 90 ° liegt komplett flach, kleinere Werte kippen das Item leicht an."},
    {"Ground height", "Bodenhöhe"},
    {"Adjusts how low resting items sit on blocks or slabs.",
     "Stellt ein, wie tief liegende Items auf Blöcken oder Stufen aufliegen."},
    {"Item size", "Item-Größe"},
    {"Scales dropped items on the ground without changing your held item.",
     "Skaliert fallengelassene Items am Boden, ohne dein Item in der Hand zu verändern."},
    {"Random resting direction", "Zufällige Liegerichtung"},
    {"Gives each dropped item a natural random facing angle instead of aligning them all the same way.",
     "Gibt jedem Item am Boden einen eigenen Winkel, statt alle exakt gleich auszurichten."},
};
static const i18n::Table table(german);
