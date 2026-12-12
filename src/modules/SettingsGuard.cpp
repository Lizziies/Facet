#include "SettingsGuard.hpp"
#include "core/Lang.hpp"
#include "core/Prefs.hpp"
#include "ui/Theme.hpp"

#include <windows.h>

#include <atomic>

namespace {

SettingsGuard* self = nullptr;
// a game that ran this long after Facet loaded got going with the settings it had
constexpr ULONGLONG healthyAfter = 3 * 60 * 1000;
constexpr ULONGLONG noticeFor = 12000;
ULONGLONG started = GetTickCount64();
bool toldHealthy = false;
std::atomic<ULONGLONG> noticeUntil{0};
bool restartSeen = false;

std::string ago(long long seconds) {
    if (seconds < 0) return i18n::tr("none yet");
    if (seconds < 60) return i18n::tr("just now");
    if (seconds < 3600) return i18n::fmt("{} min ago", seconds / 60);
    if (seconds < 86400) return i18n::fmt("{} h ago", seconds / 3600);
    return i18n::fmt("{} days ago", seconds / 86400);
}

}

SettingsGuard::SettingsGuard()
    : Module("Settings Guard",
             "Minecraft sometimes starts with your settings wiped: key and mouse bindings, video settings and your "
             "resource packs are back to default. Facet keeps a copy from a good run and writes it back when that "
             "happens. It only looks at two files every few seconds, on its own thread, so it costs no FPS. If the "
             "game keeps resetting right after a restore, Facet lets the reset stand.") {
    present("Settings Guard", "Utility", "guard", "Stops Minecraft from wiping your binds, video settings and packs.");
    self = this;
}

bool SettingsGuard::draws() const { return GetTickCount64() < noticeUntil.load(); }

void SettingsGuard::onFrame(ImDrawList*) {
    if (draws()) theme::notice(i18n::tr("Minecraft reset your settings. Facet put them back, restart the game to load them."));
}

void SettingsGuard::onDisable() { noticeUntil = 0; }

void SettingsGuard::drawSettings() {
    auto st = prefs::status();
    theme::stat("Last copy", ago(st.backupAge));
    theme::stat("Put back this session", std::to_string(st.restored));
    if (st.restartNeeded) theme::warning("Minecraft reset your settings in this session. Facet already wrote them back, they load on the next start.");
    if (st.gaveUp) theme::warning("Minecraft kept resetting right after restores, so Facet kept its settings this time.");
    ImGui::Spacing();
    if (theme::button("Keep current settings")) prefs::keepCurrent();
    theme::hint("Takes your settings as they are now as Facet's copy. Use it if you reset something on purpose.");
}

namespace settingsguard {

void tick() {
    bool on = self && self->enabled();
    if (prefs::enabled() != on) prefs::setEnabled(on);
    if (!on) return;
    prefs::tick(true);
    if (!toldHealthy && GetTickCount64() - started >= healthyAfter) {
        toldHealthy = true;
        prefs::healthy();
    }
    if (!restartSeen && prefs::status().restartNeeded) {
        restartSeen = true;
        noticeUntil = GetTickCount64() + noticeFor;
    }
}

}

static const i18n::Entry german[] = {
    {"Stops Minecraft from wiping your binds, video settings and packs.", "Verhindert, dass Minecraft Tasten, Grafik und Packs zurücksetzt."},
    {"Minecraft sometimes starts with your settings wiped: key and mouse bindings, video settings and your resource "
     "packs are back to default. Facet keeps a copy from a good run and writes it back when that happens. It only "
     "looks at two files every few seconds, on its own thread, so it costs no FPS. If the game keeps resetting right "
     "after a restore, Facet lets the reset stand.",
     "Minecraft startet manchmal mit gelöschten Einstellungen: Tastatur- und Mausbelegung, Grafik und deine Resource "
     "Packs sind wieder auf Standard. Facet hebt eine Kopie aus einem guten Lauf auf und schreibt sie dann zurück. Es "
     "schaut nur alle paar Sekunden auf zwei Dateien, in einem eigenen Thread, und kostet so keine FPS. Setzt das Spiel "
     "direkt nach dem Zurückschreiben immer wieder zurück, lässt Facet den Reset stehen."},
    {"Minecraft reset your settings. Facet put them back, restart the game to load them.",
     "Minecraft hat deine Einstellungen zurückgesetzt. Facet hat sie zurückgeholt, starte das Spiel neu."},
    {"Last copy", "Letzte Kopie"},
    {"Put back this session", "Diese Sitzung zurückgeholt"},
    {"none yet", "noch keine"},
    {"just now", "gerade eben"},
    {"{} min ago", "vor {} Min."},
    {"{} h ago", "vor {} Std."},
    {"{} days ago", "vor {} Tagen"},
    {"Minecraft reset your settings in this session. Facet already wrote them back, they load on the next start.",
     "Minecraft hat deine Einstellungen in dieser Sitzung zurückgesetzt. Facet hat sie schon zurückgeschrieben, beim nächsten Start sind sie wieder da."},
    {"Minecraft kept resetting right after restores, so Facet kept its settings this time.",
     "Minecraft hat direkt nach dem Zurückholen immer wieder zurückgesetzt, deshalb hat Facet den Reset diesmal behalten."},
    {"Keep current settings", "Aktuelle behalten"},
    {"Takes your settings as they are now as Facet's copy. Use it if you reset something on purpose.",
     "Nimmt deine Einstellungen, wie sie jetzt sind, als Facets Kopie. Nutze das, wenn du absichtlich etwas zurückgesetzt hast."},
};
static const i18n::Table table(german);
