#include "Crystal.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "game/Game.hpp"
#include "game/World.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <string>

CrystalOptimizer::CrystalOptimizer()
    : Module("Crystal Optimizer",
             "A crystal you hit disappears for you right away instead of waiting for the server. Your next right click "
             "lands on the free block, so you crystal faster by your ping. Nothing extra is sent.") {
    present("Crystal Optimizer", "Crystal", "crystal", "Hit crystals vanish at once, so your next one lands sooner.");
    warning_ = "Some servers count crystal optimizers as an advantage. Only use it where the rules allow it.";
    game::onAttack([this](const game::Ref& e) {
        if (!enabled() || !game::isCrystal(e)) return;
        if (game::hide(e, wait_)) hits_++;
    });
}

void CrystalOptimizer::readSettings() {
    wait_ = std::clamp(setting("wait", 400), 100, 1500);
}

bool CrystalOptimizer::available() const { return game::attackHooked() && world::hooked(); }

void CrystalOptimizer::onDisable() { game::unhideAll(); }

void CrystalOptimizer::drawSettings() {
    int wait = wait_;
    if (theme::slider("Max wait", &wait, 100, 1500, "%d ms")) {
        wait_ = wait;
        settings()["wait"] = wait;
        saved();
    }
    theme::hint("How long a hit crystal stays hidden if the server doesn't remove it. A bit more than your ping is right.");
    ImGui::Spacing();
    theme::stat("Crystals removed instantly", std::to_string(hits_.load()));
    theme::stat("Hidden right now", std::to_string(game::hiddenCount()));
    // Flarial fires its attack event before the game's attack and this listener runs after it, so with both
    // optimizers on, whatever Flarial changes on the crystal is already there when its box is saved here
    if (client::mainChoice().main == mainclient::Kind::flarial)
        theme::hint("If Flarial's own Crystal Optimizer is on, turn one of the two off, or both work on the same crystal.");
}

static const i18n::Entry german[] = {
    {"Hit crystals vanish at once, so your next one lands sooner.", "Getroffene Crystals verschwinden sofort, dein nächster sitzt früher."},
    {"A crystal you hit disappears for you right away instead of waiting for the server. Your next right click "
     "lands on the free block, so you crystal faster by your ping. Nothing extra is sent.",
     "Ein getroffener Crystal verschwindet bei dir sofort, statt auf den Server zu warten. Dein nächster Rechtsklick trifft "
     "gleich den freien Block, so crystallst du um deinen Ping schneller. Es wird nichts zusätzlich gesendet."},
    {"Some servers count crystal optimizers as an advantage. Only use it where the rules allow it.",
     "Manche Server werten Crystal-Optimierer als Vorteil. Nur nutzen, wo die Regeln es erlauben."},
    {"Max wait", "Höchstens warten"},
    {"How long a hit crystal stays hidden if the server doesn't remove it. A bit more than your ping is right.",
     "So lange bleibt ein getroffener Crystal versteckt, falls der Server ihn nicht entfernt. Etwas mehr als dein Ping ist richtig."},
    {"Crystals removed instantly", "Crystals sofort entfernt"},
    {"Hidden right now", "Gerade versteckt"},
    {"If Flarial's own Crystal Optimizer is on, turn one of the two off, or both work on the same crystal.",
     "Wenn in Flarial dessen eigener Crystal Optimizer an ist, mach einen der beiden aus, sonst arbeiten beide am selben Crystal."},
};
static const i18n::Table table(german);
