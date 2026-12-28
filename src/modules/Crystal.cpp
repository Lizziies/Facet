#include "Crystal.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "game/CrystalWait.hpp"
#include "game/Game.hpp"
#include "game/World.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <string>

CrystalOptimizer::CrystalOptimizer()
    : Module("Crystal Optimizer",
             "A crystal you hit disappears at once instead of waiting for the server, so your next click lands on the free "
             "block. Nothing extra is sent.") {
    present("Crystal Optimizer", "Crystal", "crystal", "Your next crystal lands sooner.");
    warning_ = "Some servers count crystal optimizers as an advantage. Only use it where the rules allow it.";
    game::onAttack([this](const game::Ref& e) {
        if (!enabled() || !game::isCrystal(e)) return;
        if (game::hide(e, limit())) hits_++;
    });
}

void CrystalOptimizer::readSettings() {
    auto_ = setting("auto", !settings().contains("wait"));
    wait_ = std::clamp(setting("wait", 400), 100, 1500);
}

int CrystalOptimizer::limit() const {
    return auto_ ? game::CrystalWait::limit(game::removalMs(), wait_) : wait_.load();
}

bool CrystalOptimizer::available() const { return game::attackHooked() && world::hooked(); }

void CrystalOptimizer::onDisable() { game::unhideAll(); }

void CrystalOptimizer::drawSettings() {
    flag("Set the wait by itself", auto_, "auto",
         "Measures how long the server takes to remove a crystal and waits a bit longer than that. Until the first crystal it uses 400 ms.");
    if (!auto_)
        number("Max wait", wait_, "wait", 100, 1500, "%d ms",
               "A crystal the server doesn't remove comes back after this time. A bit more than your ping is right.");
    theme::gap();
    const int took = game::removalMs();
    theme::live("The server takes", took > 0 ? i18n::fmt("{} ms", took) : i18n::tr("not measured yet"));
    theme::live("A crystal comes back after", i18n::fmt("{} ms", limit()));
    theme::live("Crystals removed instantly", std::to_string(hits_.load()));
    if (client::mainChoice().main == mainclient::Kind::flarial)
        theme::hint("If Flarial's own Crystal Optimizer is on, turn one of the two off, or both work on the same crystal.");
}

static const i18n::Entry german[] = {
    {"Your next crystal lands sooner.", "Dein nächster Crystal sitzt früher."},
    {"Some servers count crystal optimizers as an advantage. Only use it where the rules allow it.",
     "Manche Server werten Crystal-Optimierer als Vorteil. Nur nutzen, wo die Regeln es erlauben."},
    {"Max wait", "Höchstens warten"},
    {"Crystals removed instantly", "Crystals sofort entfernt"},
    {"If Flarial's own Crystal Optimizer is on, turn one of the two off, or both work on the same crystal.",
     "Wenn in Flarial dessen eigener Crystal Optimizer an ist, mach einen der beiden aus, sonst arbeiten beide am selben Crystal."},
    {"A crystal you hit disappears at once instead of waiting for the server, so your next click lands on the free block. "
     "Nothing extra is sent.",
     "Ein getroffener Crystal verschwindet sofort, statt auf den Server zu warten. Dein nächster Klick trifft gleich den "
     "freien Block. Es wird nichts zusätzlich gesendet."},
    {"Set the wait by itself", "Wartezeit selbst einstellen lassen"},
    {"Measures how long the server takes to remove a crystal and waits a bit longer than that. Until the first crystal it "
     "uses 400 ms.",
     "Misst, wie lange der Server zum Entfernen braucht, und wartet etwas länger. Bis zum ersten Crystal gelten 400 ms."},
    {"A crystal the server doesn't remove comes back after this time. A bit more than your ping is right.",
     "Ein Crystal, den der Server nicht entfernt, kommt nach dieser Zeit zurück. Etwas mehr als dein Ping ist richtig."},
    {"The server takes", "Der Server braucht"},
    {"not measured yet", "noch nicht gemessen"},
    {"A crystal comes back after", "Ein Crystal kommt zurück nach"},
    {"{} ms", "{} ms"},
};
static const i18n::Table table(german);
