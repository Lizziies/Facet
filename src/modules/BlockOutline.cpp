#include "BlockOutline.hpp"
#include "Scene.hpp"
#include "core/Lang.hpp"
#include "game/Equipment.hpp"
#include "game/Memory.hpp"
#include "game/Render3D.hpp"
#include "game/World.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr theme::Swatch boPalette[] = {
    {"Pink", 0xF28DB2}, {"Purple", 0xB79CFF}, {"Cyan", 0x5CE1E6}, {"Mint", 0x7FE8C3},
    {"White", 0xFFFFFF}, {"Gold", 0xFFD27A},  {"Red", 0xFF5A6E},
};
constexpr int ownAt = int(std::size(boPalette));
}

BlockOutline::BlockOutline()
    : Module("Block Outline",
             "Draws the frame around the block you aim at in your own color, as thick as you like and filled if you want.") {
    present("Block Outline", "Visual", "outline", "Your own color for the block frame.");
    world::onTick([this](uintptr_t player) { tick(player); }, "Block Outline tick");
}

bool BlockOutline::available() const { return render3d::outlineAvailable(); }

ImVec4 BlockOutline::color() const {
    return scene::color(swatch_ < ownAt ? boPalette[swatch_].rgb : own_.rgb(), float(opacity_) / 100.f);
}

void BlockOutline::tick(uintptr_t player) {
    if (!active() || armed_) return render3d::restOutline(false);
    const uintptr_t stack = world::carriedItem(player);
    const uintptr_t item = stack ? mem::pointer(mem::pointer(stack + uintptr_t(sigs::cachedOffset<struct OutlineStackItem>("stack.item", 8)))) : 0;
    if (item != held_ || ++heldFor_ > 20) {
        held_ = item;
        heldFor_ = 0;
        const std::string id = item ? equip::itemId(item) : std::string();
        weapon_ = id.ends_with("_sword") || id.ends_with("_axe") || id.ends_with(":mace") || id.ends_with(":trident") || id.ends_with("bow");
    }
    render3d::restOutline(weapon_);
}

void BlockOutline::sync() {
    const auto [r, g, b, a] = color();
    render3d::OutlineCfg cfg{active(), hideVanilla_, rainbow_, r, g, b, a};
    cfg.fill = float(fill_) / 100.f;
    cfg.rainbowSpeed = float(pace_) / 100.f;
    cfg.width = thickness_;
    cfg.shaped = shaped_;
    cfg.ownFill = ownFill_;
    const ImVec4 sides = scene::color(fillSwatch_ < ownAt ? boPalette[fillSwatch_].rgb : fillOwn_.rgb());
    cfg.fillR = sides.x, cfg.fillG = sides.y, cfg.fillB = sides.z;
    render3d::setBlockOutline(cfg);
}

void BlockOutline::readSettings() {
    swatch_ = std::clamp(setting("swatch", 0), 0, ownAt);
    rainbow_ = setting("rainbow", false);
    hideVanilla_ = setting("hideVanilla", true);
    opacity_ = std::clamp(setting("opacity", 90), 20, 100);
    thickness_ = std::clamp(setting("thickness", 1), 1, 6);
    fill_ = std::clamp(setting("fill", 0), 0, 60);
    shaped_ = setting("shaped", true);
    pace_ = std::clamp(setting("rainbowSpeed", 100), 25, 300);
    armed_ = setting("withWeapon", true);
    ownFill_ = setting("ownFill", false);
    fillSwatch_ = std::clamp(setting("fillSwatch", 4), 0, ownAt);
    ownColor(own_, "swatchCustom", {338.f, 42.f, 95.f});
    fillOwn_.load(settings(), "fillSwatchCustom");
    sync();
}

void BlockOutline::onEnable() { sync(); }
void BlockOutline::onDisable() { render3d::setBlockOutline({false}); }

void BlockOutline::preview() {
    scene::Shot s;
    s.hand = scene::Hand::sword;
    s.target = true;
    s.pitch = 0.32f;
    scene::Look mine;
    mine.outline.color = color();
    if (rainbow_) mine.outline.color = scene::rainbow(float(pace_) / 100.f, mine.outline.color.w);
    mine.outline.lines = thickness_;
    mine.outline.fill = float(fill_) / 100.f;
    scene::pair(s, mine);
}

void BlockOutline::drawSettings() {
    preview();
    theme::heading("Frame");
    flag("Rainbow", rainbow_, "rainbow");
    if (rainbow_) number("Rainbow speed", pace_, "rainbowSpeed", 25, 300, "%d %%");
    else tint("Color", "swatch", boPalette, swatch_, own_);
    number("Line thickness", thickness_, "thickness", 1, 6, "%d px");
    number("Opacity", opacity_, "opacity", 20, 100, "%d %%");

    theme::heading("Sides");
    number("Filled sides", fill_, "fill", 0, 60, fill_ ? "%d %%" : "Off");
    if (fill_) {
        flag("Sides in their own color", ownFill_, "ownFill");
        if (ownFill_) tint(nullptr, "fillSwatch", boPalette, fillSwatch_, fillOwn_);
    }

    const theme::Aside more("More");
    flag("Follow the block's shape", shaped_, "shaped", "Slabs, stairs, chests and doors get a frame that fits them.", settable(render3d::shapesKnown()));
    flag("Hide Minecraft's own frame", hideVanilla_, "hideVanilla");
    flag("Also with a weapon in hand", armed_, "withWeapon", "Off, no block gets a frame while you hold a sword, axe, mace, trident or bow.");
}

static const i18n::Entry german[] = {
    {"Your own color for the block frame.", "Eigene Farbe für den Blockrahmen."},
    {"Frame", "Rahmen"},
    {"Filled sides", "Gefüllte Flächen"},
    {"Follow the block's shape", "Form des Blocks folgen"},
    {"Line thickness", "Linienstärke"},
    {"Draws the frame around the block you aim at in your own color, as thick as you like and filled if you want.",
     "Zeichnet den Rahmen um den anvisierten Block in deiner Farbe, so dick du willst und auf Wunsch gefüllt."},
    {"Slabs, stairs, chests and doors get a frame that fits them.", "Stufen, Treppen, Truhen und Türen bekommen einen passenden Rahmen."},
    {"Hide Minecraft's own frame", "Minecrafts Rahmen ausblenden"},
    {"Also with a weapon in hand", "Auch mit Waffe in der Hand"},
    {"Off, no block gets a frame while you hold a sword, axe, mace, trident or bow.",
     "Aus: Kein Block bekommt einen Rahmen, solange du Schwert, Axt, Streitkolben, Dreizack oder Bogen hältst."},
    {"Sides", "Seiten"},
    {"Sides in their own color", "Seiten in eigener Farbe"},
};
static const i18n::Table table(german);
