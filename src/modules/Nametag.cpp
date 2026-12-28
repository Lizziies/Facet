#include "Nametag.hpp"
#include "Scene.hpp"
#include "core/Lang.hpp"
#include "game/RenderHooks.hpp"
#include "ui/Theme.hpp"

#include <algorithm>

namespace {

constexpr theme::Swatch bgPalette[] = {
    {"Obsidian", 0x0D0D12}, {"Charcoal", 0x1E1E26}, {"Pink", 0x3A192A},
    {"Purple", 0x261B3E},   {"Teal", 0x102A30},     {"Black", 0x000000},
};
constexpr theme::Swatch textPalette[] = {
    {"White", 0xFFFFFF}, {"Pink", 0xF28DB2}, {"Strong pink", 0xF850F8},
    {"Cyan", 0x5CE1E6},  {"Mint", 0x7FE8C3},       {"Gold", 0xFFD27A},
};

constexpr int bgOwnAt = int(std::size(bgPalette)), textOwnAt = int(std::size(textPalette));

void unpackRgb(unsigned hex, float& r, float& g, float& b) {
    r = float((hex >> 16) & 0xFF) / 255.f;
    g = float((hex >> 8) & 0xFF) / 255.f;
    b = float(hex & 0xFF) / 255.f;
}

}

Nametag::Nametag()
    : Module("Nametag",
             "Shows your own name in third person and sets the size and colors of all names, or hides them. Others see "
             "nothing of it.") {
    present("Nametag", "Visual", "tag", "Your name in F5, the way you like it.");
}

bool Nametag::available() const { return renderhooks::nametagAvailable(); }

unsigned Nametag::backColor() const { return bgSwatch_ < bgOwnAt ? bgPalette[bgSwatch_].rgb : bgOwn_.rgb(); }
unsigned Nametag::textColor() const { return textSwatch_ < textOwnAt ? textPalette[textSwatch_].rgb : textOwn_.rgb(); }

void Nametag::sync() {
    float br = 0.05f, bg = 0.05f, bb = 0.07f;
    float tr = 1.f, tg = 1.f, tb = 1.f;
    unpackRgb(backColor(), br, bg, bb);
    unpackRgb(textColor(), tr, tg, tb);
    renderhooks::setNametag({active(), hide_.load(), showOwn_.load(), background_ ? float(bgOpacity_.load()) / 100.f : 0.f,
                             customBg_.load(), br, bg, bb, customText_.load(), tr, tg, tb,
                             float(scalePct_.load()) / 100.f});
}

void Nametag::readSettings() {
    showOwn_ = setting("showOwn", true);
    hide_ = setting("hide", false);
    background_ = setting("background", true);
    bgOpacity_ = std::clamp(setting("bgOpacity", 25), 0, 100);
    scalePct_ = std::clamp(setting("scale", 100), 60, 160);
    customBg_ = setting("customBg", false);
    bgSwatch_ = std::clamp(setting("bgSwatch", 0), 0, bgOwnAt);
    bgOwn_.load(settings(), "bgSwatchCustom");
    customText_ = setting("customText", false);
    textSwatch_ = std::clamp(setting("textSwatch", 0), 0, textOwnAt);
    textOwn_.load(settings(), "textSwatchCustom");
    sync();
}

void Nametag::onEnable() { sync(); }
void Nametag::onDisable() { renderhooks::setNametag({false}); }

void Nametag::preview() {
    scene::Shot s;
    s.hand = scene::Hand::none;
    s.self = true;
    scene::Look vanilla, mine;
    vanilla.fov = mine.fov = 50.f;
    vanilla.tag = true;
    mine.tag = !hide_;
    mine.ownTag = !hide_ && showOwn_;
    mine.tagSize = float(scalePct_) / 100.f;
    if (customBg_) mine.tagBack = scene::color(backColor());
    mine.tagBack.w = background_ ? float(bgOpacity_) / 100.f : 0.f;
    if (customText_) mine.tagText = scene::color(textColor());
    scene::pair(s, vanilla, s, mine);
}

void Nametag::drawSettings() {
    preview();
    flag("Hide all names", hide_, "hide", "No name floats above anyone, for clean clips.");
    if (hide_) return;
    flag("Your own name in third person", showOwn_, "showOwn");
    number("Size", scalePct_, "scale", 60, 160, "%d %%");
    flag("Text in your own color", customText_, "customText");
    if (customText_) tint(nullptr, "textSwatch", textPalette, textSwatch_, textOwn_);
    flag("Box behind the name", background_, "background");
    if (!background_) return;
    number("Box opacity", bgOpacity_, "bgOpacity", 0, 100, "%d %%");
    flag("Box in your own color", customBg_, "customBg");
    if (customBg_) tint(nullptr, "bgSwatch", bgPalette, bgSwatch_, bgOwn_);
}

static const i18n::Entry german[] = {
    {"Your name in F5, the way you like it.", "Dein Name in F5, wie du willst."},
    {"Shows your own name in third person and sets the size and colors of all names, or hides them. Others see nothing of it.",
     "Zeigt deinen eigenen Namen in der dritten Person und stellt Größe und Farben aller Namen ein, oder blendet sie aus. "
     "Andere sehen davon nichts."},
    {"Hide all names", "Alle Namen ausblenden"},
    {"No name floats above anyone, for clean clips.", "Über niemandem steht ein Name, für saubere Clips."},
    {"Your own name in third person", "Eigener Name in der dritten Person"},
    {"Text in your own color", "Text in eigener Farbe"},
    {"Box behind the name", "Box hinter dem Namen"},
    {"Box in your own color", "Box in eigener Farbe"},
    {"Charcoal", "Anthrazit"},
    {"Teal", "Petrol"},
};
static const i18n::Table table(german);
