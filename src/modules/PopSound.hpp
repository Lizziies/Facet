#pragma once

#include "Module.hpp"
#include "SoundChoice.hpp"
#include "game/Game.hpp"

#include <windows.h>

#include <atomic>

// A sound of the player's choice when a totem pops, next to the game's own: one for the player's own pops, told from
// the pop animation's render hook so it plays with the animation's first frame, and one for other players' pops, told
// from the totem event the server sends about them. Each is one of Facet's 18 sounds or a .wav, .ogg or .mp3 from the
// sounds folder, at its own volume, pitch and variation.
class PopSound : public Module {
public:
    PopSound();
    ~PopSound() override;
    bool available() const override;
    void onEnable() override;
    void drawSettings() override;
    void readSettings() override;

    // any thread
    void own();
    // game thread
    void other(const game::Ref& who);
    // which half of the page shows: 0 your pops, 1 other players
    void page(int tab) { tab_ = tab; }

private:
    SoundChoice own_{"", "pop", 70, 100};
    SoundChoice others_{"others", "pop", 55, 80};
    std::atomic<bool> forOwn_{true}, forOthers_{true}, foughtOnly_{false}, rise_{false}, ownRise_{false};
    std::atomic<int> foughtWithin_{15};
    struct Run {
        ULONGLONG last = 0;
        int step = 0;
        float next(bool rise);
    };
    Run mine_, theirs_;
    int tab_ = 0;
};
