#pragma once

#include "Module.hpp"
#include "game/Game.hpp"
#include "game/Inventory.hpp"
#include "ui/Hud.hpp"

#include <windows.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

// A card after every fight: how long it ran, the hits on players and on crystals, the totems popped on both sides, the
// top CPS, the ping and the items it took, all read from what the game does anyway. A fight starts with a hit on a
// player or a crystal, a pop or a placed crystal or anchor, and ends after a few quiet seconds, when the inventory
// empties at once (a death or a new kit) or when the world goes away. The last 20 fights, the bests and the totals stay in
// config.json next to the module's settings, so profiles never carry them.
class FightStats : public Module {
public:
    static constexpr int KindCount = 9;

    struct Recap {
        float seconds = 0.f;
        int hits = 0, crystals = 0;
        // per kind of item, totems first
        std::array<int, KindCount> used{};
        int topCps = 0;
        int ping = -1;
        // totems the players fought popped, -1 when their pops could not be read
        int dealt = -1;
        // unix time the fight ended
        long long when = 0;
        // from an earlier session, read back from config.json
        bool earlier = false;
        int pops() const { return used[0]; }
    };

    struct Totals {
        int fights = 0;
        double seconds = 0.0;
        long long hits = 0, crystals = 0, pops = 0, dealt = 0;
    };

    FightStats();
    ~FightStats() override;
    bool available() const override;
    bool draws() const override;
    void onEnable() override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void drawTop() override;
    void drawText() override;
    void drawSettings() override;
    void drawRare() override;
    void preview() override;
    float picture() const override { return 176.f; }
    void readSettings() override;
    // shows a card with made-up numbers, so the settings can be seen
    void sample();
    // game thread: another player's totem popped
    void popped(const game::Ref& who);

private:
    struct Fight {
        ULONGLONG start = 0, last = 0;
        int hits = 0, crystals = 0;
        std::array<int, KindCount> used{};
        int topCps = 0;
        long long pingSum = 0;
        int pingCount = 0;
        int dealt = 0;
    };

    void attacked(bool player, bool crystal);
    void tick(uintptr_t player);
    void begin(ULONGLONG now);
    void finish();
    std::array<bool, 8> shows() const;
    ImVec2 spot(ImVec2 size) const;
    void showCard(const Recap& r);
    void history();
    void load();
    void store(const Recap& r);
    void writeRecord();

    // the fight under way and the finished ones; game thread and render thread, never held while calling the game
    mutable std::mutex lock_;
    Fight fight_;
    bool active_ = false;
    std::deque<Recap> recaps_;
    bool pending_ = false;
    std::atomic<bool> fighting_{false}, hasPending_{false};
    std::atomic<ULONGLONG> lastTick_{0};

    // game thread only
    inv::Tally tally_;
    std::array<int, KindCount> carried_{};
    bool carriedKnown_ = false;
    uintptr_t player_ = 0;
    unsigned ticks_ = 0;

    // settings
    std::atomic<int> stay_{10};
    std::atomic<int> quiet_{8};
    std::atomic<int> shortest_{5};
    std::atomic<int> where_{0}, columns_{1};
    hud::Place place_{60, 200};
    std::atomic<bool> showHits_{true}, showCrystals_{true}, showPops_{true}, showCps_{true}, showPing_{true}, showItems_{true};
    std::atomic<bool> showDealt_{true}, countUp_{true};
    // 0: "Fight over", 1: who won the pops
    std::atomic<int> headline_{1};
    // bests to beat: 0 this session, 1 all time
    std::atomic<int> bests_{1};

    // render thread
    Recap card_;
    // the best hits, crystal hits, enemy pops and top CPS of the earlier fights, which the card's fight beat in accent
    Recap best_;
    // every fight so far, kept in config.json
    Recap allBest_;
    Totals total_;
    bool loaded_ = false;
    std::atomic<bool> showing_{false};
    double shownAt_ = -1.0;
};
