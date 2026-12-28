#include "SettingsGuard.hpp"
#include "core/Guard.hpp"
#include "core/Lang.hpp"
#include "core/Prefs.hpp"
#include "core/Startup.hpp"
#include "ui/Theme.hpp"

#include <windows.h>

#include <atomic>
#include <utility>

namespace {

SettingsGuard* self = nullptr;
// a game that ran this long after Facet loaded got going with the settings it had
constexpr ULONGLONG healthyAfter = 3 * 60 * 1000;
constexpr ULONGLONG noticeFor = 12000;
constexpr ULONGLONG copiesAfter = 60000;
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
             "Minecraft sometimes starts with your settings wiped. Facet keeps a copy of your keys, video settings and "
             "resource packs and puts it back when that happens.") {
    present("Settings Guard", "Utility", "guard", "Your settings never get lost.");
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
    theme::hint("Makes Facet's copy from your settings as they are now, for when you reset something on purpose.");
}

namespace settingsguard {

static HANDLE thread = nullptr, leave = nullptr;
static ULONGLONG loadedAt = 0;

static void tick() {
    bool on = self && self->enabled();
    if (prefs::enabled() != on) prefs::setEnabled(on);
    if (!on || !startup::loaded()) return;
    const ULONGLONG now = GetTickCount64();
    if (!loadedAt) loadedAt = now;
    prefs::tick(true, now - loadedAt >= copiesAfter);
    if (!toldHealthy && GetTickCount64() - started >= healthyAfter) {
        toldHealthy = true;
        prefs::healthy();
    }
    if (!restartSeen && prefs::status().restartNeeded) {
        restartSeen = true;
        noticeUntil = GetTickCount64() + noticeFor;
    }
}

static DWORD WINAPI run(void*) {
    guard::Untimed files;
    guard::Rest rest;
    while (WaitForSingleObject(leave, 100) == WAIT_TIMEOUT) guard::call(rest, "settings guard", tick);
    return 0;
}

void start() {
    leave = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!leave) return;
    thread = CreateThread(nullptr, 0, run, nullptr, 0, nullptr);
    if (thread) SetThreadPriority(thread, THREAD_PRIORITY_BELOW_NORMAL);
}

bool stop() {
    if (leave) SetEvent(leave);
    if (thread && WaitForSingleObject(thread, 4000) != WAIT_OBJECT_0) return false;
    for (HANDLE* h : {&thread, &leave})
        if (*h) CloseHandle(std::exchange(*h, nullptr));
    return true;
}

}

static const i18n::Entry german[] = {
    {"Your settings never get lost.", "Deine Einstellungen bleiben da."},
    {"Minecraft reset your settings. Facet put them back, restart the game to load them.",
     "Minecraft hat deine Einstellungen zurückgesetzt. Facet hat sie zurückgeholt, starte das Spiel neu."},
    {"Last copy", "Letzte Kopie"},
    {"Put back this session", "Diese Sitzung zurückgeholt"},
    {"none yet", "noch keine"},
    {"just now", "gerade eben"},
    {"{} min ago", "vor {} min"},
    {"{} h ago", "vor {} h"},
    {"{} days ago", "vor {} Tagen"},
    {"Minecraft reset your settings in this session. Facet already wrote them back, they load on the next start.",
     "Minecraft hat deine Einstellungen in dieser Sitzung zurückgesetzt. Facet hat sie schon zurückgeschrieben, beim nächsten Start sind sie wieder da."},
    {"Minecraft kept resetting right after restores, so Facet kept its settings this time.",
     "Minecraft hat direkt nach dem Zurückholen immer wieder zurückgesetzt, deshalb hat Facet den Reset diesmal behalten."},
    {"Keep current settings", "Aktuelle behalten"},
    {"Minecraft sometimes starts with your settings wiped. Facet keeps a copy of your keys, video settings and resource packs "
     "and puts it back when that happens.",
     "Minecraft startet manchmal mit gelöschten Einstellungen. Facet hebt eine Kopie deiner Tasten, Grafikeinstellungen und "
     "Resource Packs auf und holt sie dann zurück."},
    {"Makes Facet's copy from your settings as they are now, for when you reset something on purpose.",
     "Macht Facets Kopie aus deinen jetzigen Einstellungen, falls du absichtlich etwas zurückgesetzt hast."},
};
static const i18n::Table table(german);
