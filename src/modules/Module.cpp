#include "Module.hpp"
#include "core/Config.hpp"

void Module::setEnabled(bool on) {
    if (on == enabled_) return;
    if (on && (!available() || yields())) return;
    enabled_ = on;
    if (on) onEnable();
    else onDisable();
    config::module(name_)["enabled"] = on;
    config::touch();
}

void Module::setBind(int vk) {
    bind_ = vk;
    auto& m = config::module(name_);
    if (vk) m["bind"] = vk;
    else m.erase("bind");
    config::touch();
}

void Module::loadConfig() {
    readSettings();
    auto& m = config::module(name_);
    enabled_ = config::read(m, "enabled", startsEnabled()) && available();
    int vk = config::read(m, "bind", 0);
    bind_ = vk >= 0x08 && vk < 0xFF ? vk : 0;
    if (enabled_) onEnable();
}

nlohmann::json& Module::settings() {
    auto& m = config::module(name_);
    auto& s = m["settings"];
    if (!s.is_object()) s = nlohmann::json::object();
    return s;
}

// Local, per-module and deliberately outside the settings exported in share codes.
bool Module::hasBookmark() const {
    const auto& entry = config::module(name_);
    auto it = entry.find("remembered");
    return it != entry.end() && it->is_object();
}

void Module::remember() {
    auto& current = settings();
    config::module(name_)["remembered"] = current;
    saved();
}

void Module::swapRemembered() {
    if (!hasBookmark()) return;
    auto& current = settings();
    auto& snapshot = config::module(name_)["remembered"];
    undo_ = nullptr;
    current.swap(snapshot);
    try {
        readSettings();
    } catch (...) {
        current.swap(snapshot);
        readSettings();
        return;
    }
    saved();
}

void Module::resetSettings() {
    auto& current = settings();
    undo_ = current;
    current = nlohmann::json::object();
    readSettings();
    saved();
}

void Module::undoReset() {
    if (undo_.is_null()) return;
    settings() = std::move(undo_);
    undo_ = nullptr;
    readSettings();
    saved();
}

void Module::saved() { config::touch(); }

void Module::present(std::string title, std::string category, std::string icon, std::string blurb) {
    title_ = std::move(title);
    category_ = std::move(category);
    icon_ = std::move(icon);
    blurb_ = std::move(blurb);
}
