#include "NullMovement.hpp"
#include "core/Lang.hpp"
#include "hook/Input.hpp"
#include "ui/Theme.hpp"

#include <algorithm>

namespace {
constexpr const char* socdModeLabels[] = {"Last key wins", "Neutral (stop)"};
}

NullMovement::NullMovement()
    : Module("Null Movement",
             "Resolves simultaneous opposing movement keys (A + D, optionally W + S) locally using either "
             "last-key-priority (Snap Tap) or neutral stop. Purely client-side keyboard filtering.") {
    present("Null Movement", "Combat", "nullmove", "SOCD strafe resolution for A+D and W+S.");
    warning_ = "Some competitive servers restrict SOCD / Snap Tap movement helpers. Check server rules before enabling.";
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

void NullMovement::save() {
    auto& s = settings();
    s["includeAd"] = includeAd_.load();
    s["includeWs"] = includeWs_.load();
    s["mode"] = mode_.load();
    s["pauseSneak"] = pauseSneak_.load();
    saved();
    sync();
}

void NullMovement::drawSettings() {
    theme::heading("Axes");
    bool ad = includeAd_;
    if (theme::toggleRow("Left / right (A + D)", ad)) {
        includeAd_ = !ad;
        save();
    }
    theme::tooltip("Resolves holding A and D at the same time during strafe fights.");

    bool ws = includeWs_;
    if (theme::toggleRow("Forward / backward (W + S)", ws)) {
        includeWs_ = !ws;
        save();
    }
    theme::tooltip("Resolves holding W and S at the same time when W-tapping or spacing.");

    theme::heading("Priority mode");
    int md = mode_;
    if (theme::chips("nmMode", socdModeLabels, md)) {
        mode_ = md;
        save();
    }
    theme::tooltip("Last key wins switches direction immediately to the newly pressed key; Neutral cancels both opposing keys cleanly.");

    bool ps = pauseSneak_;
    if (theme::toggleRow("Pause while sneaking (Shift)", ps)) {
        pauseSneak_ = !ps;
        save();
    }
    theme::tooltip("Suspends SOCD filtering while Shift is held, keeping bridging and edge positioning vanilla.");


    auto status = [&](const char* axis, bool selected, bool horizontal) {
        const bool seen = input::movementFiltered(horizontal);
        const char* state = !active() || !selected ? "Disabled"
                          : input::nullMovementPausedNow() ? "Paused (Shift held)"
                          : seen ? "Filtered this session" : "Waiting for opposing keys";
        theme::stat(axis, i18n::tr(state), active() && selected && seen ? theme::good(1.f) : 0);
    };
    status("A + D", includeAd_, true);
    status("W + S", includeWs_, false);
    theme::hint("Only active while playing with captured mouse; typing in chat or menus is never affected.");
}

static const i18n::Entry german[] = {
    {"Filtered this session", "In dieser Sitzung gefiltert"},
    {"Opposing keys filtered this session", "Gegenrichtungen gefiltert"},
    {"Waiting for opposing keys", "Warte auf Gegenrichtungen"},
    {"SOCD strafe resolution for A+D and W+S.", "SOCD-Tastenauflösung für A+D und W+S."},
    {"Resolves simultaneous opposing movement keys (A + D, optionally W + S) locally using either "
     "last-key-priority (Snap Tap) or neutral stop. Purely client-side keyboard filtering.",
     "Löst gleichzeitig gedrückte Gegentasten (A + D, optional W + S) lokal auf – wahlweise mit Vorrang für die "
     "zuletzt gedrückte Taste (Snap Tap) oder sauberem Neutral-Stopp. Rein clientseitige Tastaturfilterung."},
    {"Some competitive servers restrict SOCD / Snap Tap movement helpers. Check server rules before enabling.",
     "Manche Server schränken SOCD-/Snap-Tap-Hilfen ein. Bitte vor dem Einschalten die Serverregeln prüfen."},
    {"Axes", "Achsen"},
    {"Left / right (A + D)", "Links / rechts (A + D)"},
    {"Resolves holding A and D at the same time during strafe fights.",
     "Löst gleichzeitiges Drücken von A und D beim Strafen sauber auf."},
    {"Forward / backward (W + S)", "Vorwärts / rückwärts (W + S)"},
    {"Resolves holding W and S at the same time when W-tapping or spacing.",
     "Löst gleichzeitiges Drücken von W und S beim Abstandhalten oder W-Tapping auf."},
    {"Priority mode", "Auflösungsmodus"},
    {"Last key wins", "Letzte Taste gewinnt"},
    {"Neutral (stop)", "Neutral (Stopp)"},
    {"Last key wins switches direction immediately to the newly pressed key; Neutral cancels both opposing keys cleanly.",
     "„Letzte Taste gewinnt“ wechselt sofort in die neu gedrückte Richtung; „Neutral“ hebt beide Gegentasten auf."},
    {"Pause while sneaking (Shift)", "Beim Schleichen (Shift) pausieren"},
    {"Suspends SOCD filtering while Shift is held, keeping bridging and edge positioning vanilla.",
     "Pausiert Null Movement solange Shift gedrückt ist, damit Bauen an Blockkanten unverändert bleibt."},
    {"Status", "Status"},
    {"No axis selected", "Keine Achse gewählt"},
    {"Paused (Shift held)", "Pausiert (Shift gedrückt)"},
    {"Active in gameplay", "Im Spiel aktiv"},
    {"Disabled", "Ausgeschaltet"},
    {"Only active while playing with captured mouse; typing in chat or menus is never affected.",
     "Nur beim Spielen aktiv; Tippen im Chat oder in Menüs bleibt komplett unberührt."},
};
static const i18n::Table table(german);
