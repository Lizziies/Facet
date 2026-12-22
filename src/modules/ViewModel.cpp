#include "ViewModel.hpp"
#include "core/Lang.hpp"
#include "game/Camera.hpp"
#include "game/RenderHooks.hpp"
#include "ui/Theme.hpp"

#include <algorithm>

ViewModel::ViewModel()
    : Module("View Model",
             "Moves, scales and rotates your first-person held item (plus optional item FOV) so swords, totems and "
             "blocks take up less of your screen during fights. Purely visual, gameplay and reach stay the same.") {
    present("View Model", "Visual", "hand", "Adjust first-person hand position, size and angle.");
}

bool ViewModel::available() const { return renderhooks::viewModelAvailable(); }

void ViewModel::sync() {
    renderhooks::setViewModel({active(), x_.load(), y_.load(), z_.load(), scale_.load(), rotX_.load(), rotY_.load(), rotZ_.load(), false,
                               third_.load(), thirdX_.load(), thirdY_.load(), thirdZ_.load(), thirdScale_.load(), thirdPitch_.load(), thirdYaw_.load(), thirdRoll_.load()});
    camera::setItemFov(active() && itemFov_.load() != 70, float(itemFov_.load()));
}

void ViewModel::readSettings() {
    x_ = std::clamp(setting("x", 0.f), -1.f, 1.f);
    y_ = std::clamp(setting("y", -0.08f), -1.f, 1.f);
    z_ = std::clamp(setting("z", -0.10f), -1.f, 1.f);
    scale_ = std::clamp(setting("scale", 0.90f), 0.35f, 1.6f);
    rotX_ = std::clamp(setting("rotX", 0.f), -90.f, 90.f);
    rotY_ = std::clamp(setting("rotY", 0.f), -90.f, 90.f);
    rotZ_ = std::clamp(setting("rotZ", 0.f), -90.f, 90.f);
    third_ = setting("third", false);
    thirdX_ = std::clamp(setting("thirdX", 0.f), -1.f, 1.f);
    thirdY_ = std::clamp(setting("thirdY", 0.f), -1.f, 1.f);
    thirdZ_ = std::clamp(setting("thirdZ", 0.f), -1.f, 1.f);
    thirdScale_ = std::clamp(setting("thirdScale", 1.f), 0.35f, 1.6f);
    thirdPitch_ = std::clamp(setting("thirdPitch", 0.f), -90.f, 90.f);
    thirdYaw_ = std::clamp(setting("thirdYaw", 0.f), -90.f, 90.f);
    thirdRoll_ = std::clamp(setting("thirdRoll", 0.f), -90.f, 90.f);
    itemFov_ = std::clamp(setting("itemFov", 70), 45, 120);
    sync();
}

void ViewModel::onEnable() { sync(); }
void ViewModel::onDisable() {
    renderhooks::setViewModel({false});
    camera::setItemFov(false, 70.f);
}

void ViewModel::save() {
    auto& s = settings();
    s["x"] = x_.load();
    s["y"] = y_.load();
    s["z"] = z_.load();
    s["scale"] = scale_.load();
    s["rotX"] = rotX_.load();
    s["rotY"] = rotY_.load();
    s["rotZ"] = rotZ_.load();
    s["third"] = third_.load();
    s["thirdX"] = thirdX_.load();
    s["thirdY"] = thirdY_.load();
    s["thirdZ"] = thirdZ_.load();
    s["thirdScale"] = thirdScale_.load();
    s["thirdPitch"] = thirdPitch_.load();
    s["thirdYaw"] = thirdYaw_.load();
    s["thirdRoll"] = thirdRoll_.load();
    s["itemFov"] = itemFov_.load();
    saved();
    sync();
}

void ViewModel::drawSettings() {
    static int page = 0;
    static constexpr const char* views[] = {"First person", "Third person"};
    theme::chips("itemView", views, page);
    if (page == 1) {
        bool on = third_;
        if (theme::toggleRow("Custom third-person item", on)) {
            third_ = !on;
            save();
        }
        if (!third_) return;
        ImGui::PushID("thirdItem");
    }
    const bool third = page == 1;
    float x = x_, y = y_, z = z_, sc = scale_, rx = rotX_, ry = rotY_, rz = rotZ_;
    if (third) {
        x = thirdX_; y = thirdY_; z = thirdZ_; sc = thirdScale_;
        rx = thirdPitch_; ry = thirdYaw_; rz = thirdRoll_;
    }
    int ifov = itemFov_;
    bool changed = false;
    theme::heading("Position & Size");
    changed |= theme::sliderf("Offset X (left / right)", &x, -1.f, 1.f, 0.02f, 0.f, "%+.2f");
    changed |= theme::sliderf("Offset Y (down / up)", &y, -1.f, 1.f, 0.02f, 0.f, "%+.2f");
    changed |= theme::sliderf("Offset Z (near / far)", &z, -1.f, 1.f, 0.02f, 0.f, "%+.2f");
    changed |= theme::sliderf("Item scale", &sc, 0.35f, 1.60f, 0.05f, 1.f, "%.2f×");
    if (!third) changed |= theme::slider("Item FOV", &ifov, 45, 120, "%d°");

    theme::heading("Rotation");
    changed |= theme::sliderf("Pitch (X)", &rx, -90.f, 90.f, 2.f, 0.f, "%+.0f°");
    changed |= theme::sliderf("Yaw (Y)", &ry, -90.f, 90.f, 2.f, 0.f, "%+.0f°");
    changed |= theme::sliderf("Roll (Z)", &rz, -90.f, 90.f, 2.f, 0.f, "%+.0f°");

    if (theme::buttonRow("View Model values", "Reset")) {
        x = y = z = rx = ry = rz = 0.f;
        sc = 1.f;
        ifov = 70;
        changed = true;
    }
    if (third) {
        ImGui::PopID();
        if (changed) {
            thirdX_ = x; thirdY_ = y; thirdZ_ = z; thirdScale_ = sc;
            thirdPitch_ = rx; thirdYaw_ = ry; thirdRoll_ = rz;
            save();
        }
        return;
    }
    if (!changed) return;
    x_ = x; y_ = y; z_ = z; scale_ = sc; rotX_ = rx; rotY_ = ry; rotZ_ = rz; itemFov_ = ifov;
    save();
}

static const i18n::Entry german[] = {
    {"Adjust first-person hand position, size and angle.", "Position, Größe und Winkel deiner First-Person-Hand."},
    {"Moves, scales and rotates your first-person held item (plus optional item FOV) so swords, totems and "
     "blocks take up less of your screen during fights. Purely visual, gameplay and reach stay the same.",
     "Verschiebt, verkleinert und dreht dein Item in der Ego-Perspektive (plus optionalem Item-FOV), damit Schwert, "
     "Totem und Blöcke weniger Sicht verdecken. Rein visuell, verändert nichts am Gameplay."},
    {"First person", "Ego-Perspektive"},
    {"Third person", "Dritte Person"},
    {"Custom third-person item", "Item in der dritten Person anpassen"},
    {"Position & Size", "Position & Größe"},
    {"Offset X (left / right)", "Versatz X (links / rechts)"},
    {"Offset Y (down / up)", "Versatz Y (runter / hoch)"},
    {"Offset Z (near / far)", "Versatz Z (nah / fern)"},
    {"Item scale", "Item-Größe"},
    {"Item FOV", "Item-FOV"},
    {"Rotation", "Drehung"},
    {"Pitch (X)", "Neigung (X)"},
    {"Yaw (Y)", "Drehung (Y)"},
    {"Roll (Z)", "Kippung (Z)"},
    {"View Model values", "View-Model-Werte"},
};
static const i18n::Table table(german);
