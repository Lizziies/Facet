#pragma once

#include "Module.hpp"
#include "SoundChoice.hpp"
#include "game/Game.hpp"
#include "ui/Hud.hpp"
#include "ui/Theme.hpp"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

class KillEffects : public Module {
public:
    KillEffects();
    ~KillEffects() override;
    bool available() const override;
    bool draws() const override;
    void onEnable() override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void drawTop() override;
    void drawSettings() override;
    void drawRare() override;
    bool displayFirst() const override { return false; }
    void preview() override;
    float picture() const override { return 160.f; }
    void readSettings() override;

    void died(const game::Ref& who);
    void sample() { killed(false, "minecraft:netherite_sword"); }

private:
    struct Note {
        std::string item;
        int streak = 1;
        unsigned total = 0;
        float left = 1.f;
    };
    struct Sizes {
        look::Type main, side;
        float padX, padY, icon, gap, mark, high;
    };

    void tick(uintptr_t player);
    void killed(bool real, std::string item);
    void struck(const game::Ref& who);
    std::string iconFor(const std::string& used) const;
    std::string text(int streak) const;
    float stays() const;

    ImU32 ink(float alpha) const;
    ImU32 hitInk(float alpha) const;
    ImU32 noteInk(bool boxed) const;
    Sizes sizes(float k) const;
    ImVec2 measure(const Note& n, float k) const;
    ImVec2 spot(ImVec2 size) const;
    void paint(ImDrawList* d, ImVec2 at, const Note& n, float k, float alpha) const;

    void scene(ImDrawList* d, ImVec2 a, ImVec2 b, ImVec2 c, float markerK, float burstK, float t, uint32_t seed);
    void cross(ImDrawList* d, ImVec2 c, float px, int gap, int arms, ImU32 color, ImU32 dark) const;
    void marker(ImDrawList* d, ImVec2 c, float k, float t, uint32_t seed, bool motion);
    void hitMarker(ImDrawList* d, ImVec2 c, float k, float t);
    void flash(ImDrawList* d, ImVec2 a, ImVec2 b, float t);
    void burst(ImDrawList* d, ImVec2 c, float k, float t, uint32_t seed);

    hud::Place place_{50, 250, hud::HasBoth, look::Boxes};
    SoundChoice sound_{"", "chime", 70, 100};
    SoundChoice hitSound_{"hit", "click", 40, 100, 8};

    std::atomic<int> window_{10}, streakGap_{15};
    std::atomic<bool> text_{true}, marks_{false}, timer_{false}, counter_{false}, stay_{false};
    std::atomic<int> says_{1}, icon_{0}, length_{1800}, noteColor_{1};
    std::atomic<int> marker_{0}, markerSize_{100}, arms_{4}, reach_{5}, markerMs_{600}, color_{0};
    std::atomic<int> flash_{0}, burstSize_{100}, hitColor_{0};
    std::atomic<bool> shards_{false}, rings_{false}, hearts_{false};
    std::atomic<bool> playSound_{true}, rise_{true}, everyHit_{false}, hitAudio_{false}, mobs_{true};
    theme::Own own_, noteOwn_, hitOwn_;
    std::string words_;

    std::atomic<unsigned> kills_{0}, shows_{0}, showTotal_{0};
    std::atomic<int> streak_{0}, tryStreak_{0}, showStreak_{0};
    std::atomic<ULONGLONG> lastKill_{0}, lastTry_{0}, lastShow_{0}, lastHit_{0};
    std::mutex itemLock_;
    std::string showItem_, fetch_;
    std::atomic<ULONGLONG> fetchFrom_{0};

    game::Ref victim_;
    ULONGLONG victimAt_ = 0;
    uintptr_t heldItem_ = 0;
    std::string held_;

    unsigned seen_ = 0;
    double startedAt_ = -1.0;
    bool risen_ = false;
    int pageFrame_ = -10;
    Note shown_;
    uint32_t seed_ = 0x2545F491u;
    double previewFrom_ = -1.0;
    int previewStreak_ = 0;
};
