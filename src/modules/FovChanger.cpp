#include "FovChanger.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "game/Camera.hpp"
#include "ui/Theme.hpp"

#include <algorithm>

FovChanger::FovChanger()
    : Module("FOV Changer",
             "Sets your world field of view from 30° to 160°, beyond Minecraft's own slider. Hand and UI stay crisp, "
             "and sprint/speed FOV effects can stay proportional if you want.") {
    present("FOV Changer", "Visual", "fov", "Change your field of view from 30° to 160°.");
}

bool FovChanger::available() const { return camera::fovHooked(); }
bool FovChanger::yields() const { return !client::facetFeel(); }

std::string FovChanger::yieldNote() const {
    return i18n::fmt("{} leads the camera, so FOV Changer rests. Set Camera & input to Facet in the loader to use it.",
                     mainclient::name(client::mainChoice().main));
}

void FovChanger::sync() {
    camera::setFovOverride({active(), float(fov_.load()), keepDynamic_.load()});
}

void FovChanger::readSettings() {
    fov_ = std::clamp(setting("fov", 95), 30, 160);
    keepDynamic_ = setting("keepDynamic", true);
    sync();
}

void FovChanger::onEnable() { sync(); }
void FovChanger::onDisable() { camera::setFovOverride({false, float(fov_.load()), keepDynamic_.load()}); }

void FovChanger::drawSettings() {
    int fov = fov_;
    bool changed = theme::slider("Field of view", &fov, 30, 160, "%d°", true);
    bool dyn = keepDynamic_;
    if (theme::toggleRow("Keep sprint and speed FOV effects", dyn)) {
        dyn = !dyn;
        changed = true;
    }
    theme::hint("Works together with Smooth FOV and Zoom without extra hooks.");
    if (!changed) return;
    fov_ = fov;
    keepDynamic_ = dyn;
    settings()["fov"] = fov;
    settings()["keepDynamic"] = dyn;
    saved();
    sync();
}

static const i18n::Entry german[] = {
    {"Change your field of view from 30° to 160°.", "Stellt dein Sichtfeld von 30° bis 160° ein."},
    {"Sets your world field of view from 30° to 160°, beyond Minecraft's own slider. Hand and UI stay crisp, "
     "and sprint/speed FOV effects can stay proportional if you want.",
     "Stellt dein Sichtfeld von 30° bis 160° ein, über Minecrafts Regler hinaus. Hand und Menü bleiben unverändert, "
     "und Sprint- sowie Tempo-Effekte bleiben auf Wunsch proportional."},
    {"{} leads the camera, so FOV Changer rests. Set Camera & input to Facet in the loader to use it.",
     "{} führt die Kamera, deshalb ruht FOV Changer. Stell im Loader Kamera & Eingabe auf Facet, um es zu nutzen."},
    {"Field of view", "Sichtfeld"},
    {"Keep sprint and speed FOV effects", "Sprint- und Tempo-Sichtfeld behalten"},
    {"Works together with Smooth FOV and Zoom without extra hooks.",
     "Arbeitet direkt mit Smooth FOV und Zoom zusammen, ohne zusätzliche Hooks."},
};
static const i18n::Table table(german);
