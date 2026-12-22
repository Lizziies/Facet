#include "Nametag.hpp"
#include "core/Lang.hpp"
#include "game/RenderHooks.hpp"
#include "ui/Theme.hpp"

#include <algorithm>

namespace {

constexpr theme::Swatch bgPalette[] = {
    {"Obsidian", 0x0D0D12}, {"Charcoal", 0x1E1E26}, {"Pink Tint", 0x3A192A},
    {"Purple", 0x261B3E},   {"Teal", 0x102A30},     {"Pure Black", 0x000000},
};
constexpr theme::Swatch textPalette[] = {
    {"White", 0xFFFFFF}, {"Facet Pink", 0xF28DB2}, {"Princess Pink", 0xF850F8},
    {"Cyan", 0x5CE1E6},  {"Mint", 0x7FE8C3},       {"Gold", 0xFFD27A},
};

void unpackRgb(unsigned hex, float& r, float& g, float& b) {
    r = float((hex >> 16) & 0xFF) / 255.f;
    g = float((hex >> 8) & 0xFF) / 255.f;
    b = float(hex & 0xFF) / 255.f;
}

}

Nametag::Nametag()
    : Module("Nametag",
             "Shows your own nametag in third person, lets you style background opacity, background and text colours, "
             "scale, or hide world nametags completely for clean clips.") {
    present("Nametag", "Visual", "tag", "Own nametag in 3rd person, colours, opacity or hide.");
}

bool Nametag::available() const { return renderhooks::nametagAvailable(); }

void Nametag::sync() {
    float br = 0.05f, bg = 0.05f, bb = 0.07f;
    float tr = 1.f, tg = 1.f, tb = 1.f;
    unpackRgb(bgPalette[std::clamp(bgSwatch_.load(), 0, int(std::size(bgPalette)) - 1)].rgb, br, bg, bb);
    unpackRgb(textPalette[std::clamp(textSwatch_.load(), 0, int(std::size(textPalette)) - 1)].rgb, tr, tg, tb);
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
    bgSwatch_ = std::clamp(setting("bgSwatch", 0), 0, int(std::size(bgPalette)) - 1);
    customText_ = setting("customText", false);
    textSwatch_ = std::clamp(setting("textSwatch", 0), 0, int(std::size(textPalette)) - 1);
    sync();
}

void Nametag::onEnable() { sync(); }
void Nametag::onDisable() { renderhooks::setNametag({false}); }

void Nametag::save() {
    auto& s = settings();
    s["showOwn"] = showOwn_.load();
    s["hide"] = hide_.load();
    s["background"] = background_.load();
    s["bgOpacity"] = bgOpacity_.load();
    s["scale"] = scalePct_.load();
    s["customBg"] = customBg_.load();
    s["bgSwatch"] = bgSwatch_.load();
    s["customText"] = customText_.load();
    s["textSwatch"] = textSwatch_.load();
    saved();
    sync();
}

void Nametag::drawSettings() {
    bool h = hide_;
    if (theme::toggleRow("Hide world nametags", h)) {
        hide_ = !h;
        save();
    }
    if (!hide_) {
        bool own = showOwn_;
        if (theme::toggleRow("Show own nametag in third person", own)) {
            showOwn_ = !own;
            save();
        }
        bool plate = background_;
        if (theme::toggleRow("Show background", plate)) {
            background_ = !plate;
            save();
        }
        int op = bgOpacity_;
        if (background_ && theme::slider("Background opacity", &op, 0, 100, "%d %%")) {
            bgOpacity_ = op;
            save();
        }
        int sc = scalePct_;
        if (theme::slider("Nametag size", &sc, 60, 160, "%d %%")) {
            scalePct_ = sc;
            save();
        }
        bool cbg = customBg_;
        if (background_ && theme::toggleRow("Custom background colour", cbg)) {
            customBg_ = !cbg;
            save();
        }
        if (background_ && customBg_) {
            int p = bgSwatch_;
            if (theme::swatches("ntBgSwatch", bgPalette, p, true)) {
                bgSwatch_ = p;
                save();
            }
        }
        bool ctx = customText_;
        if (theme::toggleRow("Custom text colour", ctx)) {
            customText_ = !ctx;
            save();
        }
        if (customText_) {
            int p = textSwatch_;
            if (theme::swatches("ntTxtSwatch", textPalette, p, true)) {
                textSwatch_ = p;
                save();
            }
        }
    }
}

static const i18n::Entry german[] = {
    {"Own nametag in 3rd person, colours, opacity or hide.", "Eigenes Nametag in F5, Farben, Deckkraft oder ausblenden."},
    {"Shows your own nametag in third person, lets you style background opacity, background and text colours, "
     "scale, or hide world nametags completely for clean clips.",
     "Zeigt dein eigenes Nametag in der Third-Person-Sicht, lässt Hintergrund-Deckkraft, Farben und Größe anpassen "
     "oder blendet Nametags komplett aus."},
    {"Hide world nametags", "Nametags in der Welt ausblenden"},
    {"Show own nametag in third person", "Eigenes Nametag in Third-Person zeigen"},
    {"Show background", "Hintergrund anzeigen"},
    {"Background opacity", "Hintergrund-Deckkraft"},
    {"Nametag size", "Nametag-Größe"},
    {"Custom background colour", "Eigene Hintergrundfarbe"},
    {"Custom text colour", "Eigene Textfarbe"},
};
static const i18n::Table table(german);
