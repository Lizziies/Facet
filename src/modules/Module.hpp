#pragma once

#include "core/Config.hpp"

#include <imgui.h>
#include <json.hpp>

#include <atomic>
#include <string>
#include <vector>

class Module {
public:
    Module(std::string name, std::string about) : name_(std::move(name)), about_(std::move(about)) {}
    virtual ~Module() = default;

    // the English name the module was first saved under, kept as its config key
    const std::string& name() const { return name_; }
    // the English name shown in the menu; module names stay English in every language
    const std::string& title() const { return title_.empty() ? name_ : title_; }
    const std::string& about() const { return about_; }
    // one line for the module's card
    const std::string& blurb() const { return blurb_; }
    const std::string& category() const { return category_; }
    const std::string& icon() const { return icon_; }
    // shown in amber under the description, for modules some servers count as an advantage
    const std::string& warning() const { return warning_; }
    bool enabled() const { return enabled_; }
    void setEnabled(bool on);

    // false when the game hooks it needs are missing on this version; the module is greyed out
    virtual bool available() const { return true; }
    // on until the player turns it off, for modules that only make the game cheaper
    virtual bool startsEnabled() const { return false; }
    virtual void onFrame(ImDrawList*) {}
    virtual void drawSettings() {}
    // a module that draws on screen asks for frames; the others cost nothing while the menu is closed
    virtual bool draws() const { return false; }
    virtual void onEnable() {}
    virtual void onDisable() {}

    void loadConfig();

protected:
    nlohmann::json& settings();
    template <class T>
    T setting(const char* key, T fallback) {
        return config::read(settings(), key, fallback);
    }
    void saved();
    void present(std::string title, std::string category, std::string icon, std::string blurb);
    std::string warning_;

private:
    std::string name_, about_, title_, blurb_, category_, icon_;
    std::atomic<bool> enabled_{false};
};

namespace modules {

void init();
std::vector<Module*>& all();
void frame(ImDrawList* draw);
bool anyDraws();
void shutdown();

}
