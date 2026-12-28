#include "Hitbox.hpp"
#include "Scene.hpp"
#include "core/Lang.hpp"
#include "game/Render3D.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <iterator>
#include <string>

namespace {
constexpr theme::Swatch hbPalette[] = {
    {"White", 0xFFFFFF}, {"Pink", 0xF28DB2}, {"Purple", 0xB79CFF}, {"Mint", 0x7FE8C3},
    {"Cyan", 0x5CE1E6},  {"Gold", 0xFFD27A}, {"Red", 0xFF5A6E},
};

constexpr const char* kindKeys[] = {"playerColor", "crystalColor", "mobColor", "itemColor"};
constexpr const char* kindNames[] = {"Players", "End Crystals", "Mobs", "Dropped items"};

void rgbOf(unsigned hex, float& r, float& g, float& b) {
    r = float((hex >> 16) & 0xFF) / 255.f;
    g = float((hex >> 8) & 0xFF) / 255.f;
    b = float(hex & 0xFF) / 255.f;
}
} // namespace

Hitbox::Hitbox()
    : Module("Hitbox",
             "Shows the box a hit has to touch around players, crystals and mobs, like F3+B in Java. It only draws: no boxes "
             "through walls, no change to where you can hit.") {
    present("Hitbox", "Combat", "hitbox", "3D hitboxes like in Java (F3+B).");
}

bool Hitbox::available() const { return render3d::hitboxAvailable(); }

unsigned Hitbox::kindRgb(int kind) const {
    const int pick = kindPick_[kind];
    return pick < int(std::size(hbPalette)) ? hbPalette[pick].rgb : kindOwn_[kind].rgb();
}

void Hitbox::sync() {
    int colIdx = std::clamp(color_.load(), 0, int(std::size(hbPalette)));
    unsigned boxHex = colIdx < int(std::size(hbPalette)) ? hbPalette[colIdx].rgb : own_.rgb();
    const auto shade = [](int pick, const theme::Own& own) { return pick < int(std::size(hbPalette)) ? hbPalette[pick].rgb : own.rgb(); };
    const unsigned eyeHex = shade(eyeColor_, eyeOwn_), lookHex = shade(lookColor_, lookOwn_);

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
    cfg.width = thickness_;
    cfg.fill = float(fill_) / 100.f;
    cfg.ownKinds = kinds_;
    for (int i = 0; i < 4; i++) rgbOf(kindRgb(i), cfg.kinds[i][0], cfg.kinds[i][1], cfg.kinds[i][2]);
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
    eyeColor_ = std::clamp(setting("eyeColor", 6), 0, int(std::size(hbPalette)));
    eyeOwn_.load(settings(), "eyeColorCustom");
    lookColor_ = std::clamp(setting("lookColor", 4), 0, int(std::size(hbPalette)));
    lookOwn_.load(settings(), "lookColorCustom");
    opacity_ = std::clamp(setting("opacity", 90), 20, 100);
    maxDist_ = std::clamp(setting("maxDist", 48), 16, 96);
    own_.load(settings(), "own");
    thickness_ = std::clamp(setting("thickness", 1), 1, 6);
    fill_ = std::clamp(setting("fill", 0), 0, 60);
    kinds_ = setting("kinds", false);
    constexpr int usual[] = {1, 4, 5, 3};
    for (size_t i = 0; i < std::size(kindKeys); i++) {
        kindPick_[i] = std::clamp(setting(kindKeys[i], usual[i]), 0, int(std::size(hbPalette)));
        kindOwn_[i] = {};
        kindOwn_[i].load(settings(), (std::string(kindKeys[i]) + "Own").c_str());
    }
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
    s["thickness"] = thickness_.load();
    s["fill"] = fill_.load();
    s["kinds"] = kinds_.load();
    for (size_t i = 0; i < std::size(kindKeys); i++) {
        s[kindKeys[i]] = kindPick_[i];
        kindOwn_[i].store(s, (std::string(kindKeys[i]) + "Own").c_str());
    }
    saved();
    sync();
}

void Hitbox::preview() {
    const float t = scene::loop(2.4f);
    scene::Shot s;
    s.hand = scene::Hand::sword;
    s.aside = true;
    if (hurtFlash_) s.flash = scene::rise(t, 0.8f, 0.84f) - scene::rise(t, 1.3f, 1.34f);
    scene::Look vanilla, mine;
    vanilla.fov = mine.fov = 56.f;
    mine.boxPlayers = players_;
    mine.boxCrystals = crystals_;
    auto& box = mine.box;
    const float alpha = float(opacity_) / 100.f;
    const int pick = std::clamp(color_.load(), 0, int(std::size(hbPalette)));
    box.on = true;
    box.color = rainbow_ ? scene::rainbow(float(rainbowSpeed_) / 100.f, alpha) : scene::color(pick < int(std::size(hbPalette)) ? hbPalette[pick].rgb : own_.rgb(), alpha);
    box.lines = thickness_;
    box.fill = float(fill_) / 100.f;
    box.crystal = box.color;
    if (kinds_ && !rainbow_) {
        box.color = scene::color(kindRgb(0), alpha);
        box.crystal = scene::color(kindRgb(1), alpha);
    }
    if (s.flash > 0.5f) box.color = {1.f, 0.2f, 0.2f, alpha};
    if (eyeLine_) box.eye = scene::color(hbPalette[std::clamp(eyeColor_.load(), 0, int(std::size(hbPalette)) - 1)].rgb, alpha);
    if (lookVector_) box.reach = lookLength_;
    box.look = scene::color(hbPalette[std::clamp(lookColor_.load(), 0, int(std::size(hbPalette)) - 1)].rgb, alpha);
    scene::pair(s, vanilla, s, mine);
}

void Hitbox::drawSettings() {
    preview();
    theme::heading("Boxes around");
    flag("Players", players_, "players");
    flag("End Crystals", crystals_, "crystals");
    flag("Mobs", mobs_, "mobs");
    flag("Dropped items", items_, "items");

    theme::heading("Look");
    flag("Rainbow", rainbow_, "rainbow");
    flag("A color for each kind", kinds_, "kinds", nullptr, !rainbow_);
    if (rainbow_) {
        number("Rainbow speed", rainbowSpeed_, "rainbowSpeed", 25, 300, "%d %%");
    } else if (kinds_) {
        const std::atomic<bool>* shown[] = {&players_, &crystals_, &mobs_, &items_};
        for (int i = 0; i < 4; i++) {
            if (!*shown[i]) continue;
            theme::name(kindNames[i]);
            if (theme::ownSwatches(kindKeys[i], hbPalette, kindPick_[i], kindOwn_[i])) save();
            theme::gap();
        }
    } else {
        theme::name("Color");
        int col = color_;
        if (theme::ownSwatches("hbCol", hbPalette, col, own_)) {
            color_ = col;
            save();
        }
        theme::gap();
    }
    number("Opacity", opacity_, "opacity", 20, 100, "%d %%");
    number("Line thickness", thickness_, "thickness", 1, 6, "%d px");
    number("Filled sides", fill_, "fill", 0, 60, fill_ ? "%d %%" : "Off");
    flag("Red after a hit", hurtFlash_, "hurtFlash", "The box turns red while its player or mob has just been hurt.");

    theme::heading("Eyes");
    flag("Line at eye height", eyeLine_, "eyeLine");
    if (eyeLine_) tint(nullptr, "eyeColor", hbPalette, eyeColor_, eyeOwn_);
    flag("Line of sight", lookVector_, "lookVector", "Shows where a player or mob is looking.");
    if (lookVector_) {
        tint(nullptr, "lookColor", hbPalette, lookColor_, lookOwn_);
        real("Length", lookLength_, "lookLength", 0.5f, 4.f, 0.25f, 2.f, "%.2f m");
    }

    const theme::Aside more("More");
    number("Max distance", maxDist_, "maxDist", 16, 96, "%d m");
    flag("Yourself in third person", self_, "self");
    flag("Hide invisible entities", hideInvisible_, "hideInvisible", "Invisible players and mobs get no box, just as Minecraft hides them.");
    if (items_)
        flag("Box follows Item Physics", followItems_, "followItems", "Off shows the game's own box, which stays where it is when Item Physics lays the item down.");
}

static const i18n::Entry german[] = {
    {"3D hitboxes like in Java (F3+B).", "3D-Hitboxen wie in Java (F3+B)."},
    {"Players", "Spieler"},
    {"%d m", "%d m"},
    {"%.2f m", "%.2f m"},
    {"End Crystals", "End-Crystals"},
    {"Mobs", "Mobs"},
    {"Dropped items", "Fallengelassene Items"},
    {"Box follows Item Physics", "Box folgt Item Physics"},
    {"Hide invisible entities", "Unsichtbare Ziele ausblenden"},
    {"Invisible players and mobs get no box, just as Minecraft hides them.",
     "Unsichtbare Spieler und Mobs bekommen keine Box, so wie Minecraft sie versteckt."},
    {"Line of sight", "Blickrichtung"},
    {"The box turns red while its player or mob has just been hurt.",
     "Die Box wird rot, solange ihr Spieler oder Mob gerade Schaden bekommen hat."},
    {"Rainbow", "Regenbogen"},
    {"Rainbow speed", "Tempo des Regenbogens"},
    {"Opacity", "Deckkraft"},
    {"Max distance", "Maximale Distanz"},
    {"Shows the box a hit has to touch around players, crystals and mobs, like F3+B in Java. It only draws: no boxes through "
     "walls, no change to where you can hit.",
     "Zeigt die Box um Spieler, Crystals und Mobs, die ein Treffer berühren muss, wie F3+B in Java. Es wird nur gezeichnet: "
     "keine Boxen durch Wände, keine Änderung daran, wo du triffst."},
    {"Boxes around", "Boxen um"},
    {"Yourself in third person", "Dich in der Außenansicht"},
    {"Off shows the game's own box, which stays where it is when Item Physics lays the item down.",
     "Aus zeigt die Box des Spiels. Sie bleibt, wo sie ist, wenn Item Physics das Item hinlegt."},
    {"A color for each kind", "Eigene Farbe je Art"},
    {"Red after a hit", "Rot nach einem Treffer"},
    {"Eyes", "Augen"},
    {"Line at eye height", "Linie auf Augenhöhe"},
    {"Shows where a player or mob is looking.", "Zeigt, wohin ein Spieler oder Mob schaut."},
    {"Length", "Länge"},
};
static const i18n::Table table(german);
