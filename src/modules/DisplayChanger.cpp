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

constexpr const char* modeLabels[] = {"Fullscreen resolution", "Window size"};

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
             "Switches Minecraft to a real fullscreen monitor resolution (e.g. 1440×1080 or 1280×720 filling the whole "
             "monitor at your current refresh rate) or a centred window size, with a 10-second Keep/Revert guard and "
             "automatic restore on Alt+Tab, disable, exit, or crash.") {
    present("Display Changer", "Utility", "display", "Fullscreen resolution at your Hz or centred window size.");
}

DisplayChanger::~DisplayChanger() {
    if (enabled()) restore();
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
    auto mons = display::enumerate();
    int curMon = display::activeMonitorIndex(input::window());
    int monIdx = monitor_.load();
    int viewIdx = (monIdx < 0 || monIdx >= int(mons.size())) ? curMon : monIdx;

    theme::heading("Display mode");
    int modePick = fullscreen_.load() ? 0 : 1;
    if (theme::chips("dispMode", modeLabels, modePick)) {
        fullscreen_ = (modePick == 0);
        save();
    }
    theme::tooltip("Fullscreen resolution fills the whole monitor at the chosen resolution and keeps your Hz. Window size resizes only the window.");

    if (fullscreen_.load()) {
        bool ra = reapplyFocus_;
        if (theme::toggleRow("Re-apply after Alt+Tab", ra)) {
            reapplyFocus_ = !ra;
            save();
        }
        theme::tooltip("Restores native desktop resolution while tabbed out and switches back when you return to Minecraft.");
    } else {
        bool bl = borderless_;
        if (theme::toggleRow("Borderless window", bl)) {
            borderless_ = !bl;
            save();
        }
        theme::tooltip("Removes title bar and window frame in window-size mode.");
    }

    if (mons.size() > 1) {
        int m = std::clamp(monitor_.load(), -1, int(mons.size()) - 1) + 1;
        if (theme::slider("Monitor", &m, 0, int(mons.size()), m ? "#%d" : i18n::tr("Current monitor"))) {
            monitor_ = m - 1;
            save();
        }
        theme::tooltip("Chooses which monitor receives the resolution or window layout (0 = current screen).");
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
    theme::tooltip("Only resolutions supporting your exact current refresh rate (Hz) are listed.");

    bool all = showAllModes_;
    if (theme::toggleRow("Show all modes at current Hz", all)) {
        showAllModes_ = !all;
        save();
    }
    theme::tooltip("Shows every additional display mode advertised by your monitor at the same refresh rate.");

    if (enabled() && theme::buttonRow("Apply resolution now", "Apply")) apply();
    if (theme::buttonRow("Restore original display", "Restore")) restore();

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

    theme::hint("Switches only when you press Apply, then asks for 10 seconds to Keep or auto-reverts. Alt+Tab, disabling, exiting, or a crash automatically restores your original resolution.");
}

static const i18n::Entry german[] = {
    {"Fullscreen resolution at your Hz or centred window size.", "Echte Vollbild-Auflösung bei deinen Hz oder zentriertes Fenster."},
    {"Switches Minecraft to a real fullscreen monitor resolution (e.g. 1440×1080 or 1280×720 filling the whole "
     "monitor at your current refresh rate) or a centred window size, with a 10-second Keep/Revert guard and "
     "automatic restore on Alt+Tab, disable, exit, or crash.",
     "Schaltet Minecraft auf eine echte bildschirmfüllende Monitor-Auflösung (z. B. 1440×1080 oder 1280×720 bei "
     "gleicher Hz-Zahl) oder ein zentriertes Fenster – mit 10-Sekunden-Bestätigung und automatischer Rückkehr bei "
     "Alt+Tab, Ausschalten, Beenden oder Absturz."},
    {"Display mode", "Anzeigemodus"},
    {"Fullscreen resolution", "Vollbild-Auflösung"},
    {"Window size", "Fenstergröße"},
    {"Fullscreen resolution fills the whole monitor at the chosen resolution and keeps your Hz. Window size resizes only the window.",
     "Vollbild-Auflösung füllt den ganzen Monitor bei gleicher Hz-Zahl. Fenstergröße ändert nur das Fenster."},
    {"Re-apply after Alt+Tab", "Nach Alt+Tab wieder anwenden"},
    {"Restores native desktop resolution while tabbed out and switches back when you return to Minecraft.",
     "Stellt beim Raustabben deine Desktop-Auflösung her und schaltet beim Zurückkehren wieder um."},
    {"Borderless window", "Randloses Fenster"},
    {"Removes title bar and window frame in window-size mode.",
     "Entfernt Titelleiste und Fensterrahmen im Fenstergrößen-Modus."},
    {"Monitor", "Monitor"},
    {"Current monitor", "Aktueller Monitor"},
    {"Chooses which monitor receives the resolution or window layout (0 = current screen).",
     "Wählt den Monitor für Auflösung oder Fenster-Layout (0 = aktueller Bildschirm)."},
    {"Resolution", "Auflösung"},
    {"Native", "Nativ"},
    {"Only resolutions supporting your exact current refresh rate (Hz) are listed.",
     "Es werden nur Auflösungen angezeigt, die deine aktuelle Bildwiederholrate (Hz) unterstützen."},
    {"Show all modes at current Hz", "Alle Modi mit aktueller Hz-Zahl zeigen"},
    {"Shows every additional display mode advertised by your monitor at the same refresh rate.",
     "Zeigt alle weiteren vom Monitor unterstützten Auflösungen bei gleicher Hz-Zahl."},
    {"Active mode", "Aktiver Modus"},
    {" (Alt+Tab paused)", " (Alt+Tab pausiert)"},
    {"Apply resolution now", "Auflösung jetzt anwenden"},
    {"Apply", "Anwenden"},
    {"Restore original display", "Ursprüngliche Anzeige wiederherstellen"},
    {"Restore", "Wiederherstellen"},
    {"Switches only when you press Apply, then asks for 10 seconds to Keep or auto-reverts. Alt+Tab, disabling, exiting, or a crash automatically restores your original resolution.",
     "Schaltet erst bei Klick auf Anwenden um und fragt 10 Sekunden lang nach „Behalten?“. Alt+Tab, Ausschalten, Beenden oder ein Absturz stellen die alte Auflösung automatisch wieder her."},
};
static const i18n::Table table(german);
