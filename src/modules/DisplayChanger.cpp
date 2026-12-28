#include "DisplayChanger.hpp"
#include "core/Lang.hpp"
#include "hook/Display.hpp"
#include "hook/Input.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr const char* modeLabels[] = {"Full screen", "Without a frame", "Window"};

// Curated common PvP & 16:9 modes shown first when available at the monitor's current Hz.
bool isCurated(int w, int h) {
    static constexpr std::pair<int, int> common[] = {
        {3840, 2160}, {2560, 1440}, {1920, 1080}, {1600, 900},
        {1440, 1080}, {1280, 720},  {1920, 1440}, {1280, 960},
    };
    for (auto [cw, ch] : common)
        if (cw == w && ch == h) return true;
    return false;
}

} // namespace

DisplayChanger::DisplayChanger()
    : Module("Display Changer",
             "Plays Minecraft in another resolution across the whole screen, such as 1440×1080, or in a window in the middle.") {
    present("Display Changer", "Utility", "display", "Stretched, with one click.");
}

void DisplayChanger::readSettings() {
    fullscreen_ = setting("fullscreen", true);
    borderless_ = setting("borderless", true);
    reapplyFocus_ = setting("reapplyFocus", true);
    showAllModes_ = setting("showAllModes", false);
    selectedW_ = std::max(0, setting("width", 0));
    selectedH_ = std::max(0, setting("height", 0));
    // Backwards compatibility with older preset index (0 native, 1 1920x1080, 2 1600x900, 3 1280x720, 4 1440x1080)
    if (selectedW_.load() == 0 && selectedH_.load() == 0) {
        int legacy = setting("preset", 0);
        static constexpr int pw[] = {0, 1920, 1600, 1280, 1440};
        static constexpr int ph[] = {0, 1080, 900, 720, 1080};
        if (legacy >= 1 && legacy <= 4) {
            selectedW_ = pw[legacy];
            selectedH_ = ph[legacy];
        }
    }
    monitor_ = -1;
    display::setReapplyOnFocus(reapplyFocus_.load());
}

void DisplayChanger::apply() {
    display::Request req;
    req.fullscreen = fullscreen_.load();
    req.borderless = borderless_.load();
    req.reapplyOnFocus = reapplyFocus_.load();
    req.monitorIdx = monitor_.load();
    req.w = selectedW_.load();
    req.h = selectedH_.load();
    req.restore = false;
    display::request(req);
}

void DisplayChanger::restore() {
    display::Request req;
    req.restore = true;
    display::request(req);
}

void DisplayChanger::onEnable() {
    monitor_ = -1;
    display::setReapplyOnFocus(reapplyFocus_.load());
}

void DisplayChanger::onDisable() { restore(); }

void DisplayChanger::save() {
    auto& s = settings();
    s["fullscreen"] = fullscreen_.load();
    s["borderless"] = borderless_.load();
    s["reapplyFocus"] = reapplyFocus_.load();
    s["showAllModes"] = showAllModes_.load();
    s["width"] = selectedW_.load();
    s["height"] = selectedH_.load();
    s.erase("monitor");
    saved();
    display::setReapplyOnFocus(reapplyFocus_.load());
}

void DisplayChanger::drawSettings() {
    auto mons = display::monitors();
    int curMon = display::activeMonitorIndex(input::window(), mons);
    int monIdx = monitor_.load();
    int viewIdx = (monIdx < 0 || monIdx >= int(mons.size())) ? curMon : monIdx;

    theme::heading("Picture mode");
    int modePick = fullscreen_ ? 0 : borderless_ ? 1 : 2;
    if (theme::chips("dispMode", modeLabels, modePick)) {
        fullscreen_ = modePick == 0;
        if (modePick) borderless_ = modePick == 1;
        save();
    }
    theme::hint(modePick == 0 ? "Fills the monitor in the resolution below and keeps your Hz."
                : modePick == 1 ? "The size below in the middle of the monitor, without title bar and edge."
                                : "The size below as an ordinary window.");

    if (mons.size() > 1) {
        int m = std::clamp(monitor_.load(), -1, int(mons.size()) - 1) + 1;
        if (theme::slider("Monitor", &m, 0, int(mons.size()), m ? "#%d" : i18n::tr("Current monitor"))) {
            monitor_ = m - 1;
            save();
        }
        theme::tooltip("0 is the monitor Minecraft is on.");
    }

    // Build dynamic resolution choices strictly filtered to the chosen monitor's current refresh rate (Hz).
    std::vector<display::Mode> shown;
    int hz = 0;
    int natW = 0, natH = 0;
    if (!mons.empty() && viewIdx >= 0 && viewIdx < int(mons.size())) {
        const auto& mon = mons[size_t(viewIdx)];
        hz = mon.hz;
        natW = mon.nativeW;
        natH = mon.nativeH;
        bool all = showAllModes_.load();
        for (const auto& md : mon.modes) {
            if (md.native || all || isCurated(md.w, md.h)) shown.push_back(md);
        }
        if (shown.empty()) shown = mon.modes;
    }

    theme::heading("Resolution");

    std::vector<std::string> labels;
    std::vector<const char*> ptrs;
    int picked = 0;
    int selW = selectedW_.load(), selH = selectedH_.load();
    labels.reserve(shown.size());
    ptrs.reserve(shown.size());
    for (size_t i = 0; i < shown.size(); i++) {
        char buf[48]{};
        if (shown[i].native)
            std::snprintf(buf, sizeof(buf), "%d\xC3\x97%d (%s)", shown[i].w, shown[i].h, i18n::tr("Native"));
        else
            std::snprintf(buf, sizeof(buf), "%d\xC3\x97%d", shown[i].w, shown[i].h);
        labels.emplace_back(buf);
        if (selW == shown[i].w && selH == shown[i].h) picked = int(i);
        else if (selW == 0 && shown[i].native) picked = int(i);
    }
    for (const auto& s : labels) ptrs.push_back(s.c_str());

    if (!ptrs.empty() && theme::chips("dispRes", ptrs, picked)) {
        if (picked >= 0 && picked < int(shown.size())) {
            selectedW_ = shown[size_t(picked)].native ? 0 : shown[size_t(picked)].w;
            selectedH_ = shown[size_t(picked)].native ? 0 : shown[size_t(picked)].h;
            save();
        }
    }
    theme::gap();

    bool all = showAllModes_;
    if (theme::toggleRow("Show all modes at current Hz", all)) {
        showAllModes_ = !all;
        save();
    }
    theme::tooltip("Every resolution your monitor can show at its refresh rate.");

    if (enabled() && theme::buttonRow("Use it now", "Apply")) apply();
    if (theme::buttonRow("Restore original display", "Restore")) restore();
    theme::hint("Changes only with Apply. If you don't confirm within 10 seconds, your old picture comes back, just like after Alt+Tab, closing the game or a crash.");

    const theme::Aside more("More");
    if (fullscreen_.load()) {
        bool ra = reapplyFocus_;
        if (theme::toggleRow("Re-apply after Alt+Tab", ra)) {
            reapplyFocus_ = !ra;
            save();
        }
        theme::tooltip("While you are tabbed out, your desktop keeps its own resolution.");
    }
    auto st = display::status();
    if (hz > 0) {
        char hzBuf[96]{};
        std::snprintf(hzBuf, sizeof(hzBuf), "%d \xC3\x97 %d  @  %d Hz", natW, natH, hz);
        theme::stat("Current monitor", hzBuf);
    }
    if (st.modeActive || st.suspended) {
        char sbuf[96]{};
        std::snprintf(sbuf, sizeof(sbuf), "%d\xC3\x97%d @ %d Hz%s", st.w, st.h, st.hz,
                      st.suspended ? i18n::tr(" (Alt+Tab paused)") : "");
        theme::stat("Active mode", sbuf, theme::accent2(1.f));
    }
}

static const i18n::Entry german[] = {
    {"Stretched, with one click.", "Stretched mit einem Klick."},
    {"Picture mode", "Bildmodus"},
    {"Full screen", "Vollbild"},
    {"Without a frame", "Randlos"},
    {"Window", "Fenster"},
    {"Re-apply after Alt+Tab", "Nach Alt+Tab wieder anwenden"},
    {"Monitor", "Monitor"},
    {"Current monitor", "Aktueller Monitor"},
    {"Resolution", "Auflösung"},
    {"Native", "Nativ"},
    {"Show all modes at current Hz", "Alle Modi mit aktueller Hz-Zahl zeigen"},
    {"Active mode", "Aktiver Modus"},
    {" (Alt+Tab paused)", " (Alt+Tab pausiert)"},
    {"Use it now", "Jetzt anwenden"},
    {"Apply", "Übernehmen"},
    {"Restore original display", "Ursprüngliche Anzeige wiederherstellen"},
    {"Restore", "Wiederherstellen"},
    {"Plays Minecraft in another resolution across the whole screen, such as 1440×1080, or in a window in the middle.",
     "Spielt Minecraft in einer anderen Auflösung auf dem ganzen Bildschirm, zum Beispiel 1440×1080, oder in einem Fenster in "
     "der Mitte."},
    {"Fills the monitor in the resolution below and keeps your Hz.", "Füllt den Monitor in der Auflösung unten und behält deine Hz."},
    {"The size below in the middle of the monitor, without title bar and edge.",
     "Die Größe unten in der Mitte des Monitors, ohne Titelleiste und Rand."},
    {"The size below as an ordinary window.", "Die Größe unten als normales Fenster."},
    {"While you are tabbed out, your desktop keeps its own resolution.",
     "Solange du rausgetabbt bist, behält dein Desktop seine eigene Auflösung."},
    {"0 is the monitor Minecraft is on.", "0 ist der Monitor, auf dem Minecraft läuft."},
    {"Every resolution your monitor can show at its refresh rate.",
     "Jede Auflösung, die dein Monitor mit seiner Bildwiederholrate zeigen kann."},
    {"Changes only with Apply. If you don't confirm within 10 seconds, your old picture comes back, just like after Alt+Tab, "
     "closing the game or a crash.",
     "Ändert sich erst mit Übernehmen. Bestätigst du nicht innerhalb von 10 Sekunden, kommt dein altes Bild zurück, genau wie "
     "nach Alt+Tab, dem Schließen des Spiels oder einem Absturz."},
};
static const i18n::Table table(german);
