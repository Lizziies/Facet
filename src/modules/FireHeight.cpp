#include "FireHeight.hpp"
#include "Scene.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "game/BlockFire.hpp"
#include "game/FireTint.hpp"
#include "game/RenderHooks.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <iterator>

namespace {
constexpr theme::Swatch firePalette[] = {
    {"Pink", 0xF28DB2}, {"Cyan", 0x5CE1E6}, {"Purple", 0xB79CFF},
    {"Mint", 0x7FE8C3}, {"Gold", 0xFFD27A}, {"Red", 0xFF5A6E}, {"White", 0xFFFFFF},
};
constexpr int paletteSize = int(std::size(firePalette));
constexpr const char* styles[] = {"Texture pack", "Flames", "Low grid"};

unsigned picked(int swatch, const theme::Own& own) {
    swatch = std::clamp(swatch, 0, paletteSize);
    return swatch < paletteSize ? firePalette[swatch].rgb : own.rgb();
}
}

FireHeight::FireHeight()
    : Module("Fire Height",
             "Makes fire smaller, colors it or hides it: the flames in front of you while you burn, and the fire on the "
             "ground. Only your own picture changes.") {
    present("Fire Height", "Visual", "fire", "Less fire on screen and ground.");
}

bool FireHeight::available() const { return renderhooks::fireAvailable() || blockfire::available(); }

void FireHeight::sync() {
    const unsigned hex = picked(swatch_, own_);
    renderhooks::FireCfg cfg;
    cfg.enabled = active();
    cfg.hide = hide_.load();
    cfg.offsetY = offsetY_.load();
    cfg.scale = scale_.load();
    cfg.opacity = float(opacity_.load()) / 100.f;
    cfg.customColor = customColor_.load();
    const auto gain = firetint::gain(hex);
    cfg.r = gain[0];
    cfg.g = gain[1];
    cfg.b = gain[2];
    renderhooks::setFireHeight(cfg);
    blockfire::set({active() && blocks_, blocksHide_, blocksTint_, float(blocksHeight_) / 100.f, picked(blocksSwatch_, blocksOwn_),
                    blockfire::Style(blocksStyle_.load())});
}

void FireHeight::readSettings() {
    hide_ = setting("hide", false);
    offsetY_ = std::clamp(setting("offsetY", -0.35f), -0.7f, 0.2f);
    scale_ = std::clamp(setting("scale", 0.75f), 0.2f, 1.2f);
    opacity_ = std::clamp(setting("opacity", 90), 15, 100);
    customColor_ = setting("customColor", false);
    swatch_ = std::clamp(setting("swatch", 0), 0, paletteSize);
    own_.load(settings(), settings().contains("swatchCustom") ? "swatchCustom" : "own");
    blocks_ = setting("blocks", true);
    blocksHide_ = setting("blocksHide", false);
    blocksHeight_ = std::clamp(setting("blocksHeight", 50), 10, 120);
    blocksTint_ = setting("blocksTint", false);
    blocksSwatch_ = std::clamp(setting("blocksSwatch", 1), 0, paletteSize);
    blocksStyle_ = std::clamp(setting("blocksStyle", blocksTint_ ? 1 : 0), 0, int(std::size(styles)) - 1);
    blocksOwn_.load(settings(), settings().contains("blocksSwatchCustom") ? "blocksSwatchCustom" : "blocksOwn");
    sync();
}

void FireHeight::onEnable() { sync(); }
void FireHeight::onDisable() {
    renderhooks::setFireHeight({false});
    blockfire::set({});
    if (client::unloading()) blockfire::finish(300);
}

void FireHeight::preview() {
    scene::Shot s;
    s.time = scene::loop(60.f);
    s.hand = scene::Hand::sword;
    s.burning = true;
    s.blaze = true;
    scene::Look mine;
    mine.fire = !hide_;
    mine.fireY = offsetY_;
    mine.fireTall = scale_;
    mine.fireAlpha = float(opacity_) / 100.f;
    mine.fireTinted = customColor_;
    mine.fireTint = picked(swatch_, own_);
    if (blocks_) {
        mine.blaze = !blocksHide_;
        mine.blazeTall = float(blocksHeight_) / 100.f;
        mine.blazeTinted = blocksTint_;
        mine.blazeTint = picked(blocksSwatch_, blocksOwn_);
        mine.blazeStyle = blocksStyle_;
    }
    scene::pair(s, mine);
}

void FireHeight::drawSettings() {
    preview();
    if (settable(renderhooks::fireAvailable())) screenSettings();
    if (settable(blockfire::available())) blockSettings();
    else {
        theme::heading("Fire on the ground");
        theme::hint("Not available on this Minecraft version.");
    }
}

void FireHeight::screenSettings() {
    theme::heading("Fire on your screen");
    theme::hint("The flames in front of you while you burn.");
    flag("Hide the flames", hide_, "hide", "You still burn and take damage.");
    if (hide_) return;
    real("Flame height", scale_, "scale", 0.20f, 1.20f, 0.05f, 0.75f, "%.2f×");
    real("Up or down", offsetY_, "offsetY", -0.70f, 0.20f, 0.05f, -0.35f, "%+.2f");
    number("Opacity", opacity_, "opacity", 15, 100, "%d %%");
    flag("Flames in your own color", customColor_, "customColor");
    if (customColor_) tint(nullptr, "swatch", firePalette, swatch_, own_);
}

void FireHeight::blockSettings() {
    theme::heading("Fire on the ground");
    theme::hint("Fire on blocks and walls, soul fire too. A change shows a moment later.");
    flag("Change burning blocks", blocks_, "blocks");
    if (!blocks_) return;
    flag("Hide fire on the ground", blocksHide_, "blocksHide");
    if (blocksHide_) return theme::warning("Hidden fire still burns you.");
    number("Height of the fire", blocksHeight_, "blocksHeight", 10, 120, "%d %%");
    if (settable(blockfire::painted())) {
        if (pick("Look", "blocksStyle", styles, blocksStyle_)) {
            settings()["blocksStylePicked"] = true;
            saved();
        }
        theme::hint(blocksStyle_ ? "Facet's own flames stand still and take every color exactly." : "The fire of your texture pack.");
    }
    if (flag("Color for this fire", blocksTint_, "blocksTint") && blocksTint_ && !settings().contains("blocksStylePicked")) {
        blocksStyle_ = 1;
        settings()["blocksStyle"] = 1;
        saved();
        sync();
    }
    if (!blocksTint_) return;
    if (!blocksStyle_) theme::hint("The fire of your texture pack is orange and swallows blue, violet and pink. Flames and Low grid show every color.");
    tint(nullptr, "blocksSwatch", firePalette, blocksSwatch_, blocksOwn_);
}

static const i18n::Entry german[] = {
    {"Less fire on screen and ground.", "Weniger Feuer im Bild und am Boden."},
    {"Fire on your screen", "Feuer in deinem Bild"},
    {"Hide the flames", "Flammen ausblenden"},
    {"Up or down", "Höher oder tiefer"},
    {"Flame height", "Flammenhöhe"},
    {"Opacity", "Deckkraft"},
    {"Fire on the ground", "Feuer auf dem Boden"},
    {"Change burning blocks", "Brennende Blöcke ändern"},
    {"Hide fire on the ground", "Feuer auf dem Boden ausblenden"},
    {"Hidden fire still burns you.", "Auch unsichtbares Feuer verbrennt dich."},
    {"Height of the fire", "Höhe des Feuers"},
    {"Texture pack", "Texture Pack"},
    {"Flames", "Flammen"},
    {"Low grid", "Flaches Gitter"},
    {"Makes fire smaller, colors it or hides it: the flames in front of you while you burn, and the fire on the ground. Only "
     "your own picture changes.",
     "Macht Feuer kleiner, färbt es oder blendet es aus: die Flammen vor dir, wenn du brennst, und das Feuer auf dem Boden. "
     "Nur dein eigenes Bild ändert sich."},
    {"The flames in front of you while you burn.", "Die Flammen vor dir, während du brennst."},
    {"You still burn and take damage.", "Du brennst weiter und bekommst Schaden."},
    {"Flames in your own color", "Flammen in eigener Farbe"},
    {"Fire on blocks and walls, soul fire too. A change shows a moment later.",
     "Feuer auf Blöcken und an Wänden, auch Seelenfeuer. Eine Änderung siehst du einen Moment später."},
    {"Facet's own flames stand still and take every color exactly.", "Facets eigene Flammen stehen still und nehmen jede Farbe genau an."},
    {"The fire of your texture pack.", "Das Feuer aus deinem Texture Pack."},
    {"Color for this fire", "Farbe für dieses Feuer"},
    {"The fire of your texture pack is orange and swallows blue, violet and pink. Flames and Low grid show every color.",
     "Das Feuer aus deinem Texture Pack ist orange und verschluckt Blau, Violett und Rosa. Flammen und Flaches Gitter zeigen "
     "jede Farbe."},
};
static const i18n::Table table(german);
