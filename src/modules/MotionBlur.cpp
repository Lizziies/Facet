#include "MotionBlur.hpp"
#include "core/Lang.hpp"
#include "hook/PostFx.hpp"
#include "ui/Theme.hpp"

#include <algorithm>

MotionBlur::MotionBlur()
    : Module("Motion Blur",
             "Blends a lean frame-rate normalized motion trail in a single DX11 fullscreen pass before the HUD draws, "
             "so menus and crosshairs stay razor-sharp. Adds zero frames of input latency and zero cost while off.") {
    present("Motion Blur", "Visual", "blur", "Smooth frame-rate normalized camera motion blur.");
    warning_ = "Uses a lightweight GPU post-processing pass while enabled and may slightly reduce FPS on older GPUs. Costs nothing when off.";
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

void MotionBlur::save() {
    auto& s = settings();
    s["strength"] = strength_.load();
    s["maxTrail"] = maxTrail_.load();
    s["centerClear"] = centerClear_.load();
    s["pauseInUi"] = pauseInUi_.load();
    saved();
    sync();
}

void MotionBlur::drawSettings() {
    int st = strength_, cap = maxTrail_, clr = centerClear_;
    bool changed = false;

    if (theme::slider("Blur strength", &st, 10, 100, "%d %%", true)) changed = true;
    theme::tooltip("Overall blur persistence; automatically normalized for your current refresh rate.");

    if (theme::slider("Max trail cap", &cap, 35, 78, "%d %%", true)) changed = true;
    theme::tooltip("Upper limit on frame blending so fast camera flicks at high FPS never smear too strongly.");

    if (theme::slider("Keep centre crisp", &clr, 0, 100, "%d %%", true)) changed = true;
    theme::tooltip("Reduces blur around your crosshair while keeping smooth motion blur toward screen edges.");

    if (changed) {
        strength_ = st;
        maxTrail_ = cap;
        centerClear_ = clr;
        save();
    }

    bool pui = pauseInUi_;
    if (theme::toggleRow("Pause in menus & inventory", pui)) {
        pauseInUi_ = !pui;
        save();
    }
    theme::tooltip("Turns off blur while a menu, chat or inventory screen is open, keeping UI sharp and saving GPU work.");

    theme::hint("Shares one single GPU pass with Saturation and keeps blur history ungraded so both work together cleanly.");
}

static const i18n::Entry german[] = {
    {"Smooth frame-rate normalized camera motion blur.", "Weiche, bildraten-angepasste Bewegungsunschärfe."},
    {"Blends a lean frame-rate normalized motion trail in a single DX11 fullscreen pass before the HUD draws, "
     "so menus and crosshairs stay razor-sharp. Adds zero frames of input latency and zero cost while off.",
     "Mischt eine schlanke, an deine FPS angepasste Bewegungsunschärfe in einem einzelnen DX11-Durchgang vor dem HUD – "
     "Menüs und Fadenkreuz bleiben gestochen scharf. Null Input-Lag, null Kosten wenn aus."},
    {"Uses a lightweight GPU post-processing pass while enabled and may slightly reduce FPS on older GPUs. Costs nothing when off.",
     "Nutzt einen sehr sparsamen GPU-Nachbearbeitungs-Durchgang und kann die Performance leicht beeinflussen. Ausgeschaltet kostet es nichts."},
    {"Blur strength", "Unschärfe-Stärke"},
    {"Overall blur persistence; automatically normalized for your current refresh rate.",
     "Gesamte Nachzieh-Stärke; passt sich automatisch an deine FPS/Hz an."},
    {"Max trail cap", "Maximales Nachziehen"},
    {"Upper limit on frame blending so fast camera flicks at high FPS never smear too strongly.",
     "Obergrenze fürs Mischen, damit schnelle Drehungen bei hohen FPS nicht zu stark schmieren."},
    {"Keep centre crisp", "Mitte scharf halten"},
    {"Reduces blur around your crosshair while keeping smooth motion blur toward screen edges.",
     "Schwächt die Unschärfe um das Fadenkreuz ab und lässt sie vor allem am Rand wirken."},
    {"Pause in menus & inventory", "In Menüs & Inventar pausieren"},
    {"Turns off blur while a menu, chat or inventory screen is open, keeping UI sharp and saving GPU work.",
     "Schaltet die Unschärfe aus, solange Menü, Chat oder Inventar offen sind – spart GPU-Last und hält Text scharf."},
    {"Shares one single GPU pass with Saturation and keeps blur history ungraded so both work together cleanly.",
     "Teilt sich einen GPU-Pass mit Saturation und mischt die Historie vor der Farbkorrektur, damit beide sauber zusammenarbeiten."},
};
static const i18n::Table table(german);
