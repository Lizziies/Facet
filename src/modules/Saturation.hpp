#pragma once

#include "Grade.hpp"
#include "Module.hpp"

#include <atomic>

// Lean single-pass DX11 colour saturation, vibrance and contrast enhancer (shares one GPU pass with Motion Blur).
// Off by default with a performance note; zero GPU cost when disabled.
class Saturation : public Module {
public:
    Saturation();
    ~Saturation() override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;
    void preview() override;

    bool uses(int saturation, int vibrance, int contrast) const;
    void use(int saturation, int vibrance, int contrast);
    static Grade worn();

private:
    void sync();
    void save();

    std::atomic<int> saturation_{130}; // percent (0..220)
    std::atomic<int> vibrance_{15};    // percent (-50..100)
    std::atomic<int> contrast_{104};   // percent (70..150)
    std::atomic<int> brightness_{100}, warmth_{0};
};
