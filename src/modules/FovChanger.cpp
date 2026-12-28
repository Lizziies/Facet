#include "FovChanger.hpp"
#include "Scene.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "game/Camera.hpp"
#include "ui/Theme.hpp"

#include <algorithm>

FovChanger::FovChanger()
    : Module("FOV Changer",
             "Sets your field of view beyond Minecraft's own slider. Your hand and the menus stay as they are.") {
    present("FOV Changer", "Visual", "fov", "Your field of view, 30° to 160°.");
}

bool FovChanger::available() const { return camera::fovHooked(); }
bool FovChanger::yields() const { return !client::facetFeel(); }

std::string FovChanger::yieldNote() const {
    return i18n::fmt("{} leads the camera, so FOV Changer rests. Set Camera & input to Facet in the launcher to use it.",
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

void FovChanger::preview() {
    scene::Look vanilla, mine;
    vanilla.fov = 70.f;
    mine.fov = float(fov_);
    scene::Shot s;
    s.hand = scene::Hand::sword;
    scene::pair(s, vanilla, s, mine);
}

void FovChanger::drawSettings() {
    static constexpr const char* names[] = {"70°", "80°", "90°", "100°", "110°", "120°"};
    preview();
    int preset = fov_ % 10 == 0 && fov_ >= 70 && fov_ <= 120 ? (fov_ - 70) / 10 : -1;
    if (theme::chips("preset", names, preset)) {
        fov_ = 70 + preset * 10;
        settings()["fov"] = fov_.load();
        saved();
        sync();
    }
    theme::gap();
    number("Field of view", fov_, "fov", 30, 160, "%d°");
    flag("Keep sprint and speed effects", keepDynamic_, "keepDynamic", "How strong they are is set in PvP Camera.");
}

static const i18n::Entry german[] = {
    {"Your field of view, 30° to 160°.", "Dein Sichtfeld von 30° bis 160°."},
    {"{} leads the camera, so FOV Changer rests. Set Camera & input to Facet in the launcher to use it.",
     "{} führt die Kamera, deshalb ruht FOV Changer. Stell im Launcher Kamera & Eingabe auf Facet, um es zu nutzen."},
    {"Field of view", "Sichtfeld"},
    {"Sets your field of view beyond Minecraft's own slider. Your hand and the menus stay as they are.",
     "Stellt dein Sichtfeld über Minecrafts Regler hinaus ein. Deine Hand und die Menüs bleiben, wie sie sind."},
    {"Keep sprint and speed effects", "Sprint- und Tempo-Effekte behalten"},
    {"How strong they are is set in PvP Camera.", "Wie stark sie sind, stellst du in PvP Camera ein."},
};
static const i18n::Table table(german);
