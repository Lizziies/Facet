#include "BlockOutline.hpp"
#include "core/Lang.hpp"
#include "game/Render3D.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr theme::Swatch boPalette[] = {
    {"Pink", 0xF28DB2}, {"Purple", 0xB79CFF}, {"Cyan", 0x5CE1E6}, {"Mint", 0x7FE8C3},
    {"White", 0xFFFFFF}, {"Gold", 0xFFD27A},  {"Red", 0xFF5A6E},  {"Custom", 0xF28DB2, true},
};
constexpr int customIdx = int(std::size(boPalette)) - 1;
}

BlockOutline::BlockOutline()
    : Module("Block Outline",
             "Draws a crisp custom-coloured 3D outline around the block you aim at using Minecraft's own depth-tested "
             "line renderer, with rainbow mode, opacity and thickness controls.") {
    present("Block Outline", "Visual", "outline", "Custom depth-tested 3D outline on targeted blocks.");
}

bool BlockOutline::available() const { return render3d::outlineAvailable(); }

void BlockOutline::sync() {
    float r = 0.95f, g = 0.55f, b = 0.70f;
    int idx = std::clamp(swatch_.load(), 0, customIdx);
    if (idx == customIdx) {
        ImGui::ColorConvertHSVtoRGB(std::fmod(hue_, 360.f) / 360.f, sat_ / 100.f, val_ / 100.f, r, g, b);
    } else {
        unsigned hex = boPalette[idx].rgb;
        r = float((hex >> 16) & 0xFF) / 255.f;
        g = float((hex >> 8) & 0xFF) / 255.f;
        b = float(hex & 0xFF) / 255.f;
    }
    render3d::setBlockOutline({active(), hideVanilla_.load(), rainbow_.load(), r, g, b, float(opacity_.load()) / 100.f,
                               0.002f, thickness_.load()});
}

void BlockOutline::readSettings() {
    swatch_ = std::clamp(setting("swatch", 0), 0, customIdx);
    rainbow_ = setting("rainbow", false);
    hideVanilla_ = setting("hideVanilla", true);
    opacity_ = std::clamp(setting("opacity", 90), 20, 100);
    thickness_ = std::clamp(setting("thickness", 1), 1, 3);
    hue_ = std::clamp(setting("hue", 338.f), 0.f, 360.f);
    sat_ = std::clamp(setting("sat", 42.f), 0.f, 100.f);
    val_ = std::clamp(setting("val", 95.f), 0.f, 100.f);
    sync();
}

void BlockOutline::onEnable() { sync(); }
void BlockOutline::onDisable() { render3d::setBlockOutline({false}); }

void BlockOutline::save() {
    auto& s = settings();
    s["swatch"] = swatch_.load();
    s["rainbow"] = rainbow_.load();
    s["hideVanilla"] = hideVanilla_.load();
    s["opacity"] = opacity_.load();
    s["thickness"] = thickness_.load();
    s["hue"] = hue_;
    s["sat"] = sat_;
    s["val"] = val_;
    saved();
    sync();
}

void BlockOutline::drawSettings() {
    theme::heading("Color");
    theme::Swatch picks[std::size(boPalette)];
    for (size_t i = 0; i < std::size(boPalette); i++) picks[i] = boPalette[i];
    float cr, cg, cb;
    ImGui::ColorConvertHSVtoRGB(std::fmod(hue_, 360.f) / 360.f, sat_ / 100.f, val_ / 100.f, cr, cg, cb);
    picks[customIdx].rgb = (unsigned(cr * 255.f + 0.5f) << 16) | (unsigned(cg * 255.f + 0.5f) << 8) | unsigned(cb * 255.f + 0.5f);

    int pick = swatch_;
    if (theme::swatches("boSwatches", picks, pick, !rainbow_)) {
        swatch_ = pick;
        rainbow_ = false;
        save();
    }
    if (swatch_ == customIdx && !rainbow_) {
        if (theme::colorEdit("boCustom", hue_, sat_, val_)) save();
    }
    bool rb = rainbow_, hv = hideVanilla_;
    if (theme::toggleRow("Rainbow", rb)) {
        rainbow_ = !rb;
        save();
    }
    if (theme::toggleRow("Hide vanilla block outline", hv)) {
        hideVanilla_ = !hv;
        save();
    }
    int op = opacity_, th = thickness_;
    bool changed = theme::slider("Opacity", &op, 20, 100, "%d %%");
    changed |= theme::slider("Line thickness", &th, 1, 3, "%d×");
    if (changed) {
        opacity_ = op;
        thickness_ = th;
        save();
    }
}

static const i18n::Entry german[] = {
    {"Custom depth-tested 3D outline on targeted blocks.", "Eigene farbige 3D-Umrandung für anvisierte Blöcke."},
    {"Draws a crisp custom-coloured 3D outline around the block you aim at using Minecraft's own depth-tested "
     "line renderer, with rainbow mode, opacity and thickness controls.",
     "Zeichnet eine klare, farbige 3D-Umrandung um den anvisierten Block über Minecrafts eigenen Tiefentest-Renderer, "
     "mit Regenbogen, Deckkraft und Linienstärke."},
    {"Hide vanilla block outline", "Standard-Blockrahmen ausblenden"},
    {"Line thickness", "Linienstärke"},
};
static const i18n::Table table(german);
