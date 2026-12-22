#include "Hitbox.hpp"
#include "core/Lang.hpp"
#include "game/Render3D.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <iterator>

namespace {
constexpr theme::Swatch hbPalette[] = {
    {"White", 0xFFFFFF}, {"Pink", 0xF28DB2}, {"Purple", 0xB79CFF}, {"Mint", 0x7FE8C3},
    {"Cyan", 0x5CE1E6},  {"Gold", 0xFFD27A}, {"Red", 0xFF5A6E},
};

void rgbOf(unsigned hex, float& r, float& g, float& b) {
    r = float((hex >> 16) & 0xFF) / 255.f;
    g = float((hex >> 8) & 0xFF) / 255.f;
    b = float(hex & 0xFF) / 255.f;
}
} // namespace

Hitbox::Hitbox()
    : Module("Hitbox",
             "Draws depth-tested 3D entity bounding boxes like Java Edition's F3+B, with customisable colours, "
             "eye-level line, look vector, hurt flash and target filters. Purely visual, never shows through walls "
             "and never changes reach or hitboxes.") {
    present("Hitbox", "Combat", "hitbox", "Depth-tested 3D entity hitboxes like Java F3+B.");
}

bool Hitbox::available() const { return render3d::hitboxAvailable(); }

void Hitbox::sync() {
    int colIdx = std::clamp(color_.load(), 0, int(std::size(hbPalette)));
    unsigned boxHex = colIdx < int(std::size(hbPalette)) ? hbPalette[colIdx].rgb : own_.rgb();
    unsigned eyeHex = hbPalette[std::clamp(eyeColor_.load(), 0, int(std::size(hbPalette)) - 1)].rgb;
    unsigned lookHex = hbPalette[std::clamp(lookColor_.load(), 0, int(std::size(hbPalette)) - 1)].rgb;

    render3d::HitboxCfg cfg;
    cfg.enabled = active();
    cfg.players = players_;
    cfg.crystals = crystals_;
    cfg.mobs = mobs_;
    cfg.items = items_;
    cfg.followItems = followItems_;
    cfg.self = self_;
    cfg.hideInvisible = hideInvisible_;
    cfg.hurtFlash = hurtFlash_;
    cfg.eyeLine = eyeLine_;
    cfg.lookVector = lookVector_;
    cfg.lookLength = lookLength_;
    cfg.rainbow = rainbow_;
    cfg.rainbowSpeed = float(rainbowSpeed_.load()) / 100.f;
    rgbOf(boxHex, cfg.r, cfg.g, cfg.b);
    rgbOf(eyeHex, cfg.eyeR, cfg.eyeG, cfg.eyeB);
    rgbOf(lookHex, cfg.lookR, cfg.lookG, cfg.lookB);
    cfg.a = float(opacity_.load()) / 100.f;
    cfg.maxDistance = float(maxDist_.load());
    render3d::setHitbox(cfg);
}

void Hitbox::readSettings() {
    players_ = setting("players", true);
    crystals_ = setting("crystals", true);
    mobs_ = setting("mobs", true);
    items_ = setting("items", false);
    followItems_ = setting("followItems", true);
    self_ = setting("self", false);
    hideInvisible_ = setting("hideInvisible", true);
    hurtFlash_ = setting("hurtFlash", false);
    eyeLine_ = setting("eyeLine", true);
    lookVector_ = setting("lookVector", true);
    lookLength_ = std::clamp(setting("lookLength", 2.0f), 0.5f, 4.0f);
    rainbow_ = setting("rainbow", false);
    rainbowSpeed_ = std::clamp(setting("rainbowSpeed", 100), 25, 300);
    color_ = std::clamp(setting("color", 0), 0, int(std::size(hbPalette)));
    eyeColor_ = std::clamp(setting("eyeColor", 6), 0, int(std::size(hbPalette)) - 1);
    lookColor_ = std::clamp(setting("lookColor", 4), 0, int(std::size(hbPalette)) - 1);
    opacity_ = std::clamp(setting("opacity", 90), 20, 100);
    maxDist_ = std::clamp(setting("maxDist", 48), 16, 96);
    own_.load(settings(), "own");
    sync();
}

void Hitbox::onEnable() { sync(); }
void Hitbox::onDisable() { sync(); }

void Hitbox::save() {
    auto& s = settings();
    s["players"] = players_.load();
    s["crystals"] = crystals_.load();
    s["mobs"] = mobs_.load();
    s["items"] = items_.load();
    s["followItems"] = followItems_.load();
    s["self"] = self_.load();
    s["hideInvisible"] = hideInvisible_.load();
    s["hurtFlash"] = hurtFlash_.load();
    s["eyeLine"] = eyeLine_.load();
    s["lookVector"] = lookVector_.load();
    s["lookLength"] = lookLength_.load();
    s["rainbow"] = rainbow_.load();
    s["rainbowSpeed"] = rainbowSpeed_.load();
    s["color"] = color_.load();
    s["eyeColor"] = eyeColor_.load();
    s["lookColor"] = lookColor_.load();
    s["opacity"] = opacity_.load();
    s["maxDist"] = maxDist_.load();
    own_.store(s, "own");
    saved();
    sync();
}

void Hitbox::drawSettings() {
    theme::heading("Targets");
    auto flag = [&](const char* label, const char* tip, std::atomic<bool>& v) {
        if (theme::toggleRow(label, v)) {
            v = !v;
            save();
        }
        theme::tooltip(tip);
    };
    flag("Players", "Draws hitboxes around other players.", players_);
    flag("End Crystals", "Draws hitboxes around End Crystals.", crystals_);
    flag("Mobs", "Draws hitboxes around animals and hostile mobs.", mobs_);
    flag("Dropped items", "Draws small boxes around dropped items on the floor.", items_);
    if (items_)
        flag("Box follows Item Physics",
             "Draws an item's box where Item Physics lays the item. Off shows the game's own box, which stays the same "
             "either way.",
             followItems_);
    flag("Own hitbox (in third person)", "Shows your own hitbox when viewing third person (F5 / FreeLook).", self_);
    flag("Hide invisible entities", "Skips entities that carry the invisibility flag, matching vanilla fairness.", hideInvisible_);

    theme::heading("Details");
    flag("Eye-height line", "Draws a horizontal band at player eye level.", eyeLine_);
    flag("Look direction vector", "Draws a line showing where each entity is looking.", lookVector_);
    if (lookVector_) {
        float ll = lookLength_;
        if (theme::sliderf("Look vector length", &ll, 0.5f, 4.0f, 0.25f, 2.0f, "%.2f m")) {
            lookLength_ = ll;
            save();
        }
        theme::tooltip("Length of the look-direction line in blocks.");
    }
    flag("Flash box on hurt", "Highlights an entity's hitbox in red while its hurt timer is active.", hurtFlash_);

    theme::heading("Colors");
    int col = color_;
    if (theme::ownSwatches("hbCol", hbPalette, col, own_, !rainbow_)) {
        color_ = col;
        rainbow_ = false;
        save();
    }
    theme::tooltip("Main wireframe colour for entity hitboxes (includes custom colour picker).");
    flag("Rainbow", "Cycles hitbox colours smoothly through the rainbow.", rainbow_);
    if (rainbow_) {
        int rs = rainbowSpeed_;
        if (theme::slider("Rainbow speed", &rs, 25, 300, "%d %%", true)) {
            rainbowSpeed_ = rs;
            save();
        }
        theme::tooltip("Speed of the rainbow colour cycle.");
    }

    if (eyeLine_) {
        theme::heading("Eye-line color");
        int ec = eyeColor_;
        if (theme::swatches("hbEyeCol", hbPalette, ec, true)) {
            eyeColor_ = ec;
            save();
        }
    }
    if (lookVector_) {
        theme::heading("Look-vector color");
        int lc = lookColor_;
        if (theme::swatches("hbLookCol", hbPalette, lc, true)) {
            lookColor_ = lc;
            save();
        }
    }

    theme::heading("Visibility");
    int op = opacity_, dist = maxDist_;
    bool changed = false;
    if (theme::slider("Opacity", &op, 20, 100, "%d %%", true)) changed = true;
    theme::tooltip("Transparency of the hitbox lines.");
    if (theme::slider("Max distance", &dist, 16, 96, "%d m")) changed = true;
    theme::tooltip("Hides hitboxes farther than this distance to keep distant views clean and fast.");
    if (changed) {
        opacity_ = op;
        maxDist_ = dist;
        save();
    }

    theme::hint("Uses Minecraft's depth buffer so boxes stay hidden behind blocks.");
}

static const i18n::Entry german[] = {
    {"Depth-tested 3D entity hitboxes like Java F3+B.", "Tiefengeprüfte 3D-Hitboxen wie in Java (F3+B)."},
    {"Draws depth-tested 3D entity bounding boxes like Java Edition's F3+B, with customisable colours, "
     "eye-level line, look vector, hurt flash and target filters. Purely visual, never shows through walls "
     "and never changes reach or hitboxes.",
     "Zeichnet tiefengeprüfte 3D-Rahmen um Spieler, Kristalle und Mobs wie Java F3+B, mit eigener Farbe, "
     "Augenhöhen-Linie, Blickvektor, Treffer-Blinken und Zielfiltern. Rein visuell, nie durch Wände."},
    {"Targets", "Ziele"},
    {"Players", "Spieler"},
    {"Draws hitboxes around other players.", "Zeichnet Hitboxen um andere Spieler."},
    {"End Crystals", "Endkristalle"},
    {"Draws hitboxes around End Crystals.", "Zeichnet Hitboxen um Endkristalle."},
    {"Mobs", "Mobs"},
    {"Draws hitboxes around animals and hostile mobs.", "Zeichnet Hitboxen um Tiere und Monster."},
    {"Dropped items", "Fallengelassene Items"},
    {"Draws small boxes around dropped items on the floor.", "Zeichnet kleine Rahmen um Items am Boden."},
    {"Box follows Item Physics", "Box folgt Item Physics"},
    {"Draws an item's box where Item Physics lays the item. Off shows the game's own box, which stays the same "
     "either way.",
     "Zeichnet die Box eines Items dort, wo Item Physics es hinlegt. Ausgeschaltet zeigt sie die Box des Spiels, die "
     "in beiden Fällen gleich bleibt."},
    {"Own hitbox (in third person)", "Eigene Hitbox (Third Person)"},
    {"Shows your own hitbox when viewing third person (F5 / FreeLook).", "Zeigt deine eigene Hitbox in der Außenansicht (F5 / FreeLook)."},
    {"Hide invisible entities", "Unsichtbare Ziele ausblenden"},
    {"Skips entities that carry the invisibility flag, matching vanilla fairness.",
     "Überspringt unsichtbare Ziele wie im Vanilla-Spiel."},
    {"Details", "Details"},
    {"Eye-height line", "Augenhöhen-Linie"},
    {"Draws a horizontal band at player eye level.", "Zeichnet eine waagerechte Linie auf Augenhöhe von Spielern."},
    {"Look direction vector", "Blickrichtungs-Vektor"},
    {"Draws a line showing where each entity is looking.", "Zeichnet eine Linie in Blickrichtung."},
    {"Look vector length", "Blickvektor-Länge"},
    {"Length of the look-direction line in blocks.", "Länge der Blicklinie in Blöcken."},
    {"Flash box on hurt", "Bei Treffer rot aufleuchten"},
    {"Highlights an entity's hitbox in red while its hurt timer is active.",
     "Färbt die Hitbox kurz rot ein, solange ein Ziel gerade Schaden bekommt."},
    {"Colors", "Farben"},
    {"Main wireframe colour for entity hitboxes (includes custom colour picker).",
     "Hauptfarbe der Hitbox-Rahmen (inkl. eigener Farbwahl)."},
    {"Rainbow", "Regenbogen"},
    {"Cycles hitbox colours smoothly through the rainbow.", "Lässt die Hitbox-Farbe weich durch den Regenbogen laufen."},
    {"Rainbow speed", "Regenbogen-Tempo"},
    {"Speed of the rainbow colour cycle.", "Geschwindigkeit des Regenbogen-Verlaufs."},
    {"Eye-line color", "Farbe Augenhöhen-Linie"},
    {"Look-vector color", "Farbe Blickvektor"},
    {"Visibility", "Sichtbarkeit"},
    {"Opacity", "Deckkraft"},
    {"Transparency of the hitbox lines.", "Sichtbarkeit der Hitbox-Linien."},
    {"Max distance", "Maximale Distanz"},
    {"Hides hitboxes farther than this distance to keep distant views clean and fast.",
     "Blendet Hitboxen jenseits dieser Entfernung aus und hält die Sicht ruhig und schnell."},
    {"Uses Minecraft's depth buffer so boxes stay hidden behind blocks.",
     "Nutzt Minecrafts Tiefenpuffer, sodass Boxen hinter Blöcken verdeckt bleiben."},
};
static const i18n::Table table(german);
