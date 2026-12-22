#pragma once

#include "core/Config.hpp"
#include "core/Guard.hpp"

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
    // the key that switches the module in game, 0 for none
    int bind() const { return bind_; }
    void setBind(int vk);
    // the key a module works with while it is on (Zoom, FreeLook, Snaplook), 0 for none
    virtual int holdKey() const { return 0; }

    // false when the game hooks it needs are missing on this version; the module is greyed out
    virtual bool available() const { return true; }
    // true while the main client leads what the module would change; it is greyed out and its page says why
    virtual bool yields() const { return false; }
    virtual std::string yieldNote() const { return {}; }
    // the main client came, went or got the camera while the game runs: a module that yields takes its key and its
    // overrides back or hands them over; on Facet's worker
    virtual void mainChanged() {}
    // true when this module is enabled, available on this version, and not yielding to a detected main client
    bool active() const { return enabled() && available() && !yields(); }
    void flipTogglePending() {
        bool was = togglePending_.load(std::memory_order_relaxed);
        while (!togglePending_.compare_exchange_weak(was, !was, std::memory_order_acq_rel)) {}
    }
    bool hasTogglePending() const { return togglePending_.load(std::memory_order_relaxed); }
    bool takeTogglePending() { return togglePending_.exchange(false, std::memory_order_acq_rel); }
    // on until the player turns it off, for modules that only make the game cheaper
    virtual bool startsEnabled() const { return false; }
    virtual void onFrame(ImDrawList*) {}
    virtual void drawSettings() {}
    // a module that draws on screen asks for frames; the others cost nothing while the menu is closed
    virtual bool draws() const { return false; }
    virtual void onEnable() {}
    virtual void onDisable() {}
    // takes the module's settings from config.json, at start and again after a profile replaced them
    virtual void readSettings() {}
    // Facet's worker, every 10 ms whether the module is on or not: file work its page or its drawing asked for
    virtual void work() {}
    // false for modules that keep the game fast or safe; profiles and share codes leave them as they are
    virtual bool inProfiles() const { return true; }
    // false for modules without configurable settings (hides the local Remember/Restore values buttons)
    virtual bool hasSettings() const { return true; }

    // the render thread's and the worker's own fault counters for onFrame and work
    guard::Rest drawing, working;

    void loadConfig();
    bool hasBookmark() const;
    void remember();
    void swapRemembered();
    // every setting back to its default; switch, key, remembered values and records stay. One step can be undone
    // until another module's page opens.
    void resetSettings();
    bool canUndoReset() const { return !undo_.is_null(); }
    void undoReset();
    void dropUndo() { undo_ = nullptr; }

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
    nlohmann::json undo_;
    std::atomic<bool> enabled_{false};
    std::atomic<int> bind_{0};
    std::atomic<bool> togglePending_{false};
};

namespace modules {

void init();
std::vector<Module*>& all();
void frame(ImDrawList* draw, const Module* skip);
void work();
void mainChanged();
bool anyDraws();
void shutdown();
// a module's key was pressed in game; the render thread switches it with its next frame
void requestToggle(size_t index);
bool togglesPending();
// switches the modules whose key was pressed and returns them, on the render thread
std::vector<Module*> applyToggles();

}
