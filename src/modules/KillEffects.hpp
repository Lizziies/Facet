#pragma once

#include "Module.hpp"
#include "SoundChoice.hpp"
#include "game/Game.hpp"
#include "ui/Hud.hpp"
#include "ui/Theme.hpp"

#include <windows.h>

#include <atomic>
#include <cstdint>

// Something to see and hear when a player you fought dies: a marker on the crosshair, a flash along the screen's
// edges, crystal shards, rings or hearts bursting from the crosshair, a line with the streak (KILL, DOUBLE KILL, ...)
// and a sound that can climb with the streak; optionally a small marker and a sound on every hit. A kill is the death
// the server tells the game about, of a player you hit within the last seconds or who stood near a crystal you hit;
// nothing is sent.
class KillEffects : public Module {
public:
    KillEffects();
    ~KillEffects() override;
    bool available() const override;
    bool draws() const override;
    void onEnable() override;
    void onFrame(ImDrawList* draw) override;
    void drawSettings() override;
    void readSettings() override;

    // game thread
    void died(const game::Ref& who);
    // a kill as it would look and sound, for the page's Try it; it does not count
    void sample() { killed(false); }

private:
    void killed(bool real);
    void struck(const game::Ref& who);
    ImU32 ink(float alpha) const;
    ImVec2 measure(float k) const;
    ImVec2 spot(ImVec2 size) const;
    void paint(ImDrawList* d, ImVec2 at, float k, float alpha, int streak, unsigned total, float left);
    // everything a kill sets off around `c`, `t` seconds after it, the flash along the edges of a..b
    void scene(ImDrawList* d, ImVec2 a, ImVec2 b, ImVec2 c, float markerK, float burstK, float t, uint32_t seed);
    void marker(ImDrawList* d, ImVec2 c, float k, float t, uint32_t seed, bool motion);
    void hitMarker(ImDrawList* d, ImVec2 c, float k, float t);
    void flash(ImDrawList* d, ImVec2 a, ImVec2 b, float t);
    void burst(ImDrawList* d, ImVec2 c, float k, float t, uint32_t seed);
    void preview();

    hud::Place place_{50, 250, hud::HasBoth};
    SoundChoice sound_{"", "chime", 70, 100};
    SoundChoice hitSound_{"hit", "click", 40, 100, 8};

    // settings
    std::atomic<int> window_{10}, streakGap_{15}, marker_{0}, markerSize_{100}, color_{0}, flash_{35};
    // the colour after the last swatch
    theme::Own own_;
    std::atomic<int> burstSize_{100}, length_{1800};
    std::atomic<bool> text_{true}, counter_{true}, playSound_{true}, rise_{true}, everyHit_{false}, hitAudio_{false};
    std::atomic<bool> shards_{true}, rings_{false}, hearts_{false};

    // game thread and the Try it button, read by the render thread
    std::atomic<unsigned> kills_{0}, shows_{0}, showTotal_{0};
    std::atomic<int> streak_{0}, tryStreak_{0}, showStreak_{0};
    std::atomic<ULONGLONG> lastKill_{0}, lastTry_{0}, lastShow_{0};
    // the last hit on a player, for the small marker on every hit
    std::atomic<ULONGLONG> lastHit_{0};

    // game thread only
    game::Ref victim_;
    ULONGLONG victimAt_ = 0;

    // render thread
    unsigned seen_ = 0;
    double startedAt_ = -1.0;
    // the frame this page was last drawn; while it shows, the page draws the effects in front of the menu
    int pageFrame_ = -10;
    int shownStreak_ = 0;
    unsigned shownTotal_ = 0;
    uint32_t seed_ = 0x2545F491u;
    double previewFrom_ = -1.0;
    int previewStreak_ = 0;
};
