#include "NullMovement.hpp"
#include "core/Lang.hpp"
#include "hook/Input.hpp"
#include "ui/Theme.hpp"

#include <algorithm>

namespace {
constexpr const char* socdModeLabels[] = {"Last key wins", "Stand still"};
}

NullMovement::NullMovement()
    : Module("Null Movement",
             "Hold two opposite movement keys, such as A and D, and the last one counts, or you stand still. Facet only "
             "decides which of your own keys the game hears.") {
    present("Null Movement", "Combat", "nullmove", "A and D never cancel out.");
    warning_ = "Some servers don't allow this. Only use it where the rules do.";
}

NullMovement::~NullMovement() { input::setNullMovement(false, false); }

void NullMovement::sync() {
    input::setNullMovement(active(), includeWs_.load(), includeAd_.load(), mode_.load(), pauseSneak_.load());
}

void NullMovement::readSettings() {
    includeAd_ = setting("includeAd", true);
    includeWs_ = setting("includeWs", false);
    mode_ = std::clamp(setting("mode", 0), 0, int(std::size(socdModeLabels)) - 1);
    pauseSneak_ = setting("pauseSneak", false);
    sync();
}

void NullMovement::onEnable() { sync(); }
void NullMovement::onDisable() { input::setNullMovement(false, false); }



void NullMovement::drawSettings() {
    flag("Left and right (A + D)", includeAd_, "includeAd");
    flag("Forward and back (W + S)", includeWs_, "includeWs");
    pick("With both keys down", "mode", socdModeLabels, mode_);

    const theme::Aside more("More");
    flag("Pause while sneaking", pauseSneak_, "pauseSneak", "Building at an edge then feels like without Facet.");
    auto status = [&](const char* axis, bool selected, bool horizontal) {
        const bool seen = input::movementFiltered(horizontal);
        const char* state = !active() || !selected ? "off" : input::nullMovementPausedNow() ? "paused while sneaking" : seen ? "used this session" : "waiting for both keys";
        theme::live(axis, i18n::tr(state), active() && selected && seen ? theme::good(1.f) : 0);
    };
    status("A + D", includeAd_, true);
    status("W + S", includeWs_, false);
}

static const i18n::Entry german[] = {
    {"A and D never cancel out.", "A und D heben sich nie auf."},
    {"Some servers don't allow this. Only use it where the rules do.",
     "Manche Server erlauben das nicht. Nur nutzen, wo die Regeln es zulassen."},
    {"Last key wins", "Letzte Taste gewinnt"},
    {"Stand still", "Stehen bleiben"},
    {"Status", "Status"},
    {"Hold two opposite movement keys, such as A and D, and the last one counts, or you stand still. Facet only decides which "
     "of your own keys the game hears.",
     "Hältst du zwei entgegengesetzte Lauftasten, etwa A und D, zählt die letzte, oder du bleibst stehen. Facet entscheidet "
     "nur, welche deiner eigenen Tasten das Spiel hört."},
    {"Left and right (A + D)", "Links und rechts (A + D)"},
    {"Forward and back (W + S)", "Vor und zurück (W + S)"},
    {"With both keys down", "Wenn beide gedrückt sind"},
    {"Pause while sneaking", "Beim Schleichen pausieren"},
    {"Building at an edge then feels like without Facet.", "Bauen an einer Kante fühlt sich dann an wie ohne Facet."},
    {"paused while sneaking", "pausiert beim Schleichen"},
    {"used this session", "in dieser Sitzung benutzt"},
    {"waiting for both keys", "wartet auf beide Tasten"},
};
static const i18n::Table table(german);
