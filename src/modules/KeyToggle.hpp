#pragma once

#include "Module.hpp"
#include "hook/KeyLatch.hpp"
#include "ui/Hud.hpp"
#include "ui/Readout.hpp"
#include "ui/Theme.hpp"

#include <atomic>

class KeyToggle : public Module {
public:
    KeyToggle(std::string name, std::string about, int which, readout::Slot slot);
    ~KeyToggle() override;
    bool draws() const override;
    void onEnable() override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void drawText() override;
    void drawSettings() override;
    void drawRare() override;
    bool displayFirst() const override { return false; }
    void readSettings() override;
    void work() override;

protected:
    enum Way : int { Tap, DoubleTap, Always };
    virtual const char* endsLabel() const = 0;
    virtual const char* endsNote() const = 0;
    const int which_;

private:
    enum State : int { Off, Tapped, Held, Kept };

    void applied() override { sync(); }
    void sync();
    void tick(uintptr_t player);
    State state() const;
    const char* label() const;
    std::string named() const;
    ImVec2 measure(const readout::Sheet& s) const;
    void paint(ImDrawList* d, const readout::Sheet& s, ImVec2 at, ImVec2 size, float alpha, bool sample) const;

    const readout::Slot slot_;
    std::atomic<int> way_{Tap};
    std::atomic<bool> hold_{true}, ends_{false};
    std::atomic<int> holdMs_{300}, doubleMs_{300};
    std::atomic<bool> show_{true}, showOff_{false}, word_{true};
    std::atomic<int> color_{1};
    hud::Place place_{60, 200, hud::HasText, look::Boxes | look::Rows};
    theme::Own own_;
    readout::Layout layout_;
    uintptr_t level_ = 0;
    std::atomic<bool> moving_{false};
    float shown_ = 0.f;
};

class ToggleSprint : public KeyToggle {
public:
    ToggleSprint();
    void readSettings() override;

private:
    const char* endsLabel() const override;
    const char* endsNote() const override;
};

class ToggleSneak : public KeyToggle {
public:
    ToggleSneak();

private:
    const char* endsLabel() const override;
    const char* endsNote() const override;
};
