#pragma once

#include "Module.hpp"

#include <atomic>

// Smooth camera zoom with hold or toggle key (default C in standalone mode), scroll wheel adjustment and mouse sensitivity scaling.
class Zoom : public Module {
public:
    Zoom();
    ~Zoom() override;
    bool available() const override;
    bool yields() const override;
    std::string yieldNote() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void mainChanged() override { syncKey(); }
    void drawSettings() override;
    void preview() override;
    int holdKey() const override { return key_; }

private:
    void syncKey();
    void syncState(bool active);
    void onWheel(float notches);
    void applied() override { syncKey(); }
    float mouseScale(float fov) const;
    void save();

    std::atomic<int> key_{'C'};
    std::atomic<bool> holdMode_{true};
    std::atomic<int> targetFov_{26};
    std::atomic<bool> smooth_{true};
    std::atomic<int> smoothMs_{75};
    std::atomic<bool> scrollZoom_{true};
    std::atomic<bool> scaleSens_{true}, keepWheel_{false};
    std::atomic<int> mouse_{100}, step_{4};
    std::atomic<float> kept_{0.f};
    std::atomic<bool> zoomed_{false};
    std::atomic<float> liveFov_{26.f};
};
