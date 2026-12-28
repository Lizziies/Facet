#include "BlockHit.hpp"
#include "Scene.hpp"
#include "core/Lang.hpp"
#include "game/RenderHooks.hpp"
#include "ui/Theme.hpp"

#include <algorithm>

BlockHit::BlockHit()
    : Module("Block Hit",
             "Hold right click with a sword and it tilts into the guard you know from 1.7. It only changes how your hand "
             "looks, not damage or blocking.") {
    present("Block Hit", "Combat", "blockhit", "Block with your sword like in 1.7.");
}

bool BlockHit::available() const { return renderhooks::viewModelAvailable(); }

void BlockHit::sync() {
    renderhooks::setBlockHit({active(), boost_.load(), duration_.load(), third_.load(), height_.load(), hideCrosshair_.load(), side_.load(), axes_.load()});
}

void BlockHit::readSettings() {
    duration_ = std::clamp(setting("durationMs", 120), 0, 500);
    height_ = std::clamp(setting("height", 0.f), -0.5f, 0.5f);
    third_ = setting("third", true);
    boost_ = std::clamp(setting("intensity", 1.f), 0.4f, 1.6f);
    hideCrosshair_ = setting("hideCrosshair", false);
    side_ = std::clamp(setting("side", 0.f), -0.5f, 0.5f);
    axes_ = setting("axes", false);
    sync();
}

void BlockHit::onEnable() { sync(); }
void BlockHit::onDisable() { renderhooks::setBlockHit({false, 1.f}); }

void BlockHit::preview() {
    // right click held for a second, over and over
    const float t = scene::loop(2.6f), ease = float(duration_) * 0.001f;
    scene::Shot s;
    s.time = t;
    s.hand = scene::Hand::sword;
    s.guard = scene::rise(t, 0.6f, 0.6f + ease) - scene::rise(t, 1.8f, 1.8f + ease);
    scene::Look mine;
    mine.guard = boost_;
    mine.guardHeight = height_;
    mine.guardSide = side_;
    mine.noCrosshair = hideCrosshair_ && s.guard > 0.05f;
    scene::pair(s, mine);
}

void BlockHit::drawSettings() {
    preview();
    real("Tilt intensity", boost_, "intensity", 0.4f, 1.6f, 0.05f, 1.f, "%.2fx");
    real("Down / Up", height_, "height", -0.5f, 0.5f, 0.01f, 0.f, "%+.2f");
    real("Left / Right", side_, "side", -0.5f, 0.5f, 0.01f, 0.f, "%+.2f");
    flag("With axes too", axes_, "axes");

    const theme::Aside more("More");
    number("Transition time", duration_, "durationMs", 0, 500, "%d ms");
    flag("Also in third person", third_, "third");
    flag("Hide crosshair while blocking", hideCrosshair_, "hideCrosshair", "Minecraft's crosshair and Custom Crosshair both.");
}

static const i18n::Entry german[] = {
    {"Block with your sword like in 1.7.", "Mit dem Schwert blocken wie in 1.7."},
    {"Transition time", "Dauer der Bewegung"},
    {"Also in third person", "Auch in der dritten Person"},
    {"Tilt intensity", "Neigungsstärke"},
    {"Hide crosshair while blocking", "Fadenkreuz beim Blocken ausblenden"},
    {"Hold right click with a sword and it tilts into the guard you know from 1.7. It only changes how your hand looks, not "
     "damage or blocking.",
     "Halte mit einem Schwert Rechtsklick, und es kippt in die Blockhaltung aus 1.7. Das ändert nur, wie deine Hand aussieht, "
     "nicht Schaden oder Blocken."},
    {"With axes too", "Auch mit Äxten"},
    {"Minecraft's crosshair and Custom Crosshair both.", "Das von Minecraft und Custom Crosshair."},
};
static const i18n::Table table(german);
