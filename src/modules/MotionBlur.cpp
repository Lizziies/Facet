#include "MotionBlur.hpp"
#include "Scene.hpp"
#include "core/Lang.hpp"
#include "hook/PostFx.hpp"
#include "ui/Theme.hpp"

#include <algorithm>

MotionBlur::MotionBlur()
    : Module("Motion Blur",
             "Blurs the world softly while you turn, the same at any frame rate. Menus and the crosshair stay sharp.") {
    present("Motion Blur", "Visual", "blur", "Soft blur when you turn.");
    warning_ = "May lower FPS a little on older graphics cards. Costs nothing when off.";
}

MotionBlur::~MotionBlur() { postfx::setMotionBlur(false, 0.f); }

void MotionBlur::sync() {
    postfx::setMotionBlur(active(), float(strength_.load(std::memory_order_relaxed)) / 100.f,
                          float(maxTrail_.load(std::memory_order_relaxed)) / 100.f,
                          float(centerClear_.load(std::memory_order_relaxed)) / 100.f,
                          pauseInUi_.load(std::memory_order_relaxed));
}

void MotionBlur::readSettings() {
    strength_ = std::clamp(setting("strength", 25), 10, 100);
    maxTrail_ = std::clamp(setting("maxTrail", 72), 35, 78);
    centerClear_ = std::clamp(setting("centerClear", 0), 0, 100);
    pauseInUi_ = setting("pauseInUi", true);
    sync();
}

void MotionBlur::onEnable() { sync(); }
void MotionBlur::onDisable() { postfx::setMotionBlur(false, 0.f); }

void MotionBlur::preview() {
    // looking left and right, as fast as in a fight
    constexpr float length = 2.6f, turn = 2.f * 3.14159265f / length;
    const float t = scene::loop(length);
    scene::Shot s;
    s.time = t;
    s.hand = scene::Hand::sword;
    s.yaw = 0.3f * std::sin(t * turn);
    scene::Look mine;
    mine.trail = std::min(float(maxTrail_) / 100.f, std::sqrt(float(strength_) / 100.f));
    mine.clear = float(centerClear_) / 100.f;
    mine.pan = 0.3f * turn * std::cos(t * turn) * 0.045f;
    scene::pair(s, mine);
}

void MotionBlur::drawSettings() {
    preview();
    number("Strength", strength_, "strength", 10, 100, "%d %%");
    number("Keep the middle sharp", centerClear_, "centerClear", 0, 100, centerClear_ ? "%d %%" : "Off");

    const theme::Aside more("More");
    number("Longest trail", maxTrail_, "maxTrail", 35, 78, "%d %%", "Keeps very fast turns from smearing.");
    flag("Pause in menus and inventories", pauseInUi_, "pauseInUi");
}

static const i18n::Entry german[] = {
    {"Soft blur when you turn.", "Weiche Unschärfe beim Drehen."},
    {"Blurs the world softly while you turn, the same at any frame rate. Menus and the crosshair stay sharp.",
     "Macht die Welt beim Drehen weich unscharf, bei jeder Bildrate gleich. Menüs und Fadenkreuz bleiben scharf."},
    {"May lower FPS a little on older graphics cards. Costs nothing when off.",
     "Kann auf älteren Grafikkarten etwas FPS kosten. Ausgeschaltet kostet es nichts."},
    {"Longest trail", "Längste Spur"},
    {"Keeps very fast turns from smearing.", "Damit schnelle Drehungen nicht verschmieren."},
    {"Keep the middle sharp", "Mitte scharf halten"},
    {"Pause in menus and inventories", "In Menüs und Inventaren pausieren"},
};
static const i18n::Table table(german);
