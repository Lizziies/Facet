#include "BlockHit.hpp"
#include "core/Lang.hpp"
#include "game/RenderHooks.hpp"
#include "ui/Theme.hpp"

#include <algorithm>

BlockHit::BlockHit()
    : Module("Block Hit",
             "Brings back the classic 1.7 sword guard tilt in first person whenever you hold right click with a sword. "
             "Purely visual animation on your own hand — sends no extra packets and never changes damage or blocking.") {
    present("Block Hit", "Combat", "blockhit", "Classic 1.7 visual sword block-hit animation.");
}

bool BlockHit::available() const { return renderhooks::viewModelAvailable(); }

void BlockHit::sync() {
    renderhooks::setBlockHit({active(), boost_.load(), duration_.load(), third_.load(), height_.load(), hideCrosshair_.load()});
}

void BlockHit::readSettings() {
    duration_ = std::clamp(setting("durationMs", 120), 0, 500);
    height_ = std::clamp(setting("height", 0.f), -0.5f, 0.5f);
    third_ = setting("third", true);
    boost_ = std::clamp(setting("intensity", 1.f), 0.4f, 1.6f);
    hideCrosshair_ = setting("hideCrosshair", false);
    sync();
}

void BlockHit::onEnable() { sync(); }
void BlockHit::onDisable() { renderhooks::setBlockHit({false, 1.f}); }

void BlockHit::drawSettings() {
    float b = boost_;
    if (theme::sliderf("Tilt intensity", &b, 0.4f, 1.6f, 0.05f, 1.f, "%.2f×")) {
        boost_ = b;
        settings()["intensity"] = b;
        saved();
        sync();
    }
    float y = height_;
    int ms = duration_;
    bool third = third_;
    bool changed = theme::sliderf("Guard height", &y, -0.5f, 0.5f, 0.01f, 0.f, "%+.2f");
    changed |= theme::slider("Transition time", &ms, 0, 500, "%d ms");
    if (theme::toggleRow("Also in third person", third)) { third = !third; changed = true; }
    if (changed) {
        height_ = y; duration_ = ms; third_ = third;
        settings()["height"] = y;
        settings()["durationMs"] = ms;
        settings()["third"] = third;
        saved();
        sync();
    }
    bool hide = hideCrosshair_;
    if (theme::toggleRow("Hide crosshair while blocking", hide)) {
        hideCrosshair_ = !hide;
        settings()["hideCrosshair"] = !hide;
        saved();
        sync();
    }
    theme::hint("Hides both the vanilla and the custom crosshair while the block pose is held.");
    theme::hint("Combines cleanly with View Model. Purely visual on your screen.");
}

static const i18n::Entry german[] = {
    {"Classic 1.7 visual sword block-hit animation.", "Klassische visuelle 1.7-Schwert-Blockhit-Animation."},
    {"Brings back the classic 1.7 sword guard tilt in first person whenever you hold right click with a sword. "
     "Purely visual animation on your own hand — sends no extra packets and never changes damage or blocking.",
     "Bringt die klassische 1.7-Schwert-Blockhaltung zurück, sobald du mit einem Schwert Rechtsklick hältst. "
     "Rein visuelle Hand-Animation – sendet keine Pakete und verändert keinen Schaden."},
    {"Guard height", "Schwerthöhe"},
    {"Transition time", "Dauer der Bewegung"},
    {"Also in third person", "Auch in der dritten Person"},
    {"Tilt intensity", "Neigungsstärke"},
    {"Combines cleanly with View Model. Purely visual on your screen.",
     "Kombiniert sich sauber mit View Model. Rein visuell auf deinem Bildschirm."},
    {"Hide crosshair while blocking", "Fadenkreuz beim Blocken ausblenden"},
    {"Hides both the vanilla and the custom crosshair while the block pose is held.",
     "Blendet das normale und das eigene Fadenkreuz aus, solange die Blockhaltung aktiv ist."},
};
static const i18n::Table table(german);
