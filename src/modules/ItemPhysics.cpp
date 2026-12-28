#include "ItemPhysics.hpp"
#include "Scene.hpp"
#include "core/Lang.hpp"
#include "core/ServerChoice.hpp"
#include "game/RenderHooks.hpp"
#include "ui/Theme.hpp"

#include <algorithm>

using serverchoice::Answer;
using serverchoice::Topic;

ItemPhysics::ItemPhysics()
    : Module("Item Physics",
             "Dropped items lie on the ground instead of hovering and spinning.") {
    present("Item Physics", "Visual", "physics", "Items lie flat on the ground.");
}

bool ItemPhysics::available() const { return renderhooks::itemPhysicsAvailable(); }
bool ItemPhysics::yields() const { return serverchoice::answer(Topic::items) == Answer::off; }

std::string ItemPhysics::yieldNote() const { return i18n::tr("You picked off for this server, so Item Physics rests here."); }

void ItemPhysics::work() {
    if (const int now = int(serverchoice::answer(Topic::items)); now != answer_) {
        answer_ = now;
        sync();
    }
}

void ItemPhysics::sync() {
    renderhooks::layEverywhere(serverchoice::answer(Topic::items) == Answer::on);
    renderhooks::setItemPhysics(active(), float(spin_.load()) / 100.f, float(tiltDeg_.load()), lift_.load(),
                                float(scale_.load()) / 100.f, randomYaw_.load());
}

void ItemPhysics::readSettings() {
    spin_ = std::clamp(setting("spin", 100), 0, 200);
    tiltDeg_ = std::clamp(setting("tiltDeg", 90), 0, 90);
    lift_ = std::clamp(setting("lift", 0.f), -0.15f, 0.25f);
    scale_ = std::clamp(setting("scale", 100), 60, 150);
    randomYaw_ = setting("randomYaw", true);
    sync();
}

void ItemPhysics::onEnable() { sync(); }
void ItemPhysics::onDisable() { renderhooks::setItemPhysics(false, 1.f); }

void ItemPhysics::preview() {
    // the item drops, tumbles and comes to rest
    const float t = scene::loop(3.6f), down = std::clamp((t - 0.2f) / 0.7f, 0.f, 1.f);
    scene::Shot s;
    s.time = t;
    s.hand = scene::Hand::none;
    s.drop = true;
    s.pitch = 0.42f;
    s.fall = 1.1f * (1.f - down * down);
    scene::Look vanilla, mine;
    vanilla.fov = mine.fov = 48.f;
    mine.lying = true;
    mine.lyingTilt = float(tiltDeg_);
    mine.lyingY = lift_;
    mine.dropSize = float(scale_) / 100.f;
    mine.dropSpin = float(spin_) / 100.f;
    mine.dropYaw = randomYaw_ ? 35.f : 0.f;
    scene::pair(s, vanilla, s, mine);
}

void ItemPhysics::drawSettings() {
    preview();
    number("Size", scale_, "scale", 60, 150, "%d %%");
    number("Angle on the ground", tiltDeg_, "tiltDeg", 0, 90, "%d°", "90° lies flat, less leans up.");
    real("Height above the ground", lift_, "lift", -0.15f, 0.25f, 0.01f, 0.f, "%+.2f");

    const theme::Aside more("More");
    number("Spin while falling", spin_, "spin", 0, 200, spin_ ? "%d %%" : "Off");
    flag("Every item turned its own way", randomYaw_, "randomYaw");
}

static const i18n::Entry german[] = {
    {"Items lie flat on the ground.", "Items liegen flach am Boden."},
    {"Dropped items lie on the ground instead of hovering and spinning.",
     "Fallengelassene Items liegen auf dem Boden, statt zu schweben und sich zu drehen."},
    {"You picked off for this server, so Item Physics rests here.", "Du hast für diesen Server Aus gewählt, deshalb ruht Item Physics hier."},
    {"Spin while falling", "Drehung im Fallen"},
    {"Angle on the ground", "Winkel am Boden"},
    {"90° lies flat, less leans up.", "90° liegt flach, weniger lehnt sich hoch."},
    {"Height above the ground", "Höhe über dem Boden"},
    {"Every item turned its own way", "Jedes Item anders gedreht"},
};
static const i18n::Table table(german);
