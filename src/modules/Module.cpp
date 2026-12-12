#include "Module.hpp"
#include "core/Config.hpp"

void Module::setEnabled(bool on) {
    if (on == enabled_) return;
    if (on && !available()) return;
    enabled_ = on;
    if (on) onEnable();
    else onDisable();
    config::module(name_)["enabled"] = on;
    config::touch();
}

void Module::loadConfig() {
    auto& m = config::module(name_);
    enabled_ = config::read(m, "enabled", startsEnabled()) && available();
    if (enabled_) onEnable();
}

nlohmann::json& Module::settings() {
    auto& m = config::module(name_);
    auto& s = m["settings"];
    if (!s.is_object()) s = nlohmann::json::object();
    return s;
}

void Module::saved() { config::touch(); }

void Module::present(std::string title, std::string category, std::string icon, std::string blurb) {
    title_ = std::move(title);
    category_ = std::move(category);
    icon_ = std::move(icon);
    blurb_ = std::move(blurb);
}
