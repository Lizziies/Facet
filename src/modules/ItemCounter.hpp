#pragma once

#include "Module.hpp"
#include "ui/Hud.hpp"
#include "ui/Theme.hpp"

#include <windows.h>

#include <array>
#include <atomic>
#include <cstdint>

// How many crystals, anchors, glowstone, obsidian, pearls and more the player carries, read from their own inventory
// once per tick and shown as a small display. Totems are left to OderSo's Totem Count.
class ItemCounter : public Module {
public:
    static constexpr int ItemCount = 12;
    enum Style { Pill, Tiles, Clean };
    enum Layout { Row, Column };
    enum Show { Always, Holding, Fights, Low };

    struct Cell {
        int item = 0;
        int count = 0;
        // 0 to 1 while an entry slides in or out
        float shown = 1.f;
        // 1 right after the count changed, back to 0 within a moment
        float bump = 0.f;
        // above 0 after the count went up, below after it went down
        float flash = 0.f;
        // the last change and how long ago it was, for the floating +/- label
        int delta = 0;
        float deltaAge = 1.f;
    };

    ItemCounter();
    bool available() const override;
    bool draws() const override;
    void onFrame(ImDrawList* draw) override;
    void drawTop() override;
    void drawText() override;
    void drawSettings() override;
    void drawRare() override;
    void preview() override;
    void readSettings() override;
    void onEnable() override;
    void onDisable() override;

private:
    struct Live {
        int last = -1;
        float shown = 0.f, bump = 0.f, flash = 0.f;
        int delta = 0;
        float deltaAge = 1.f;
    };

    void tick(uintptr_t player);
    int kindOf(uintptr_t item);
    bool fresh() const;
    bool wanted() const;
    bool low(int item, int count) const;
    bool listed(int item, int count) const;
    ImVec2 measure(const Cell* cells, int n, float k) const;
    ImVec2 spot(ImVec2 size) const;
    void paint(ImDrawList* d, ImVec2 at, float k, float alpha, const Cell* cells, int n) const;
    int sample(Cell* out, int mode) const;
    bool choice(const char* label, const char* id, std::span<const char* const> names, int& value);
    bool tick(const char* label, bool& value, bool usable = true);
    void itemRow(int pos);
    bool arrow(const char* id, bool up, bool usable);
    void save();

    // written on the game thread, read by the overlay
    std::array<std::atomic<int>, ItemCount> counts_{};
    std::atomic<int> held_{-1};
    std::atomic<ULONGLONG> seen_{0};
    std::atomic<ULONGLONG> fight_{0};
    std::atomic<bool> searching_{true};

    // game thread only: what each slot (36 and the offhand) held last tick
    std::array<uintptr_t, 37> memoItem_{};
    std::array<int, 37> memoKind_{};
    uintptr_t memoPlayer_ = 0;
    unsigned long long memoAt_ = 0;
    bool countLogged_ = false;

    // settings, touched only on the render thread
    std::array<bool, ItemCount> on_{};
    std::array<int, ItemCount> warn_{};
    std::array<int, ItemCount> order_{};
    int style_ = Pill;
    int layout_ = Column;
    int spacing_ = 10;
    // a swatch, or the own colour after the last one
    int color_ = 0;
    theme::Own own_;
    unsigned numberRgb() const;
    int show_ = Always;
    int stay_ = 15;
    int iconSize_ = 100;
    int lowColor_ = 0;
    theme::Own lowOwn_;
    unsigned lowRgb() const;
    bool names_ = false;
    bool hideEmpty_ = false;
    bool warnLow_ = true;
    bool pulse_ = true;
    bool animate_ = true;
    bool deltas_ = false;

    // render thread
    std::array<Live, ItemCount> live_{};
    float alpha_ = 0.f;
    bool away_ = false;    // hidden behind a Minecraft screen
    double backAt_ = -1.0; // when it was last back from one
    // the item whose warning slider is open in the menu
    int open_ = -1;
    hud::Place place_{60, 200, hud::HasBoth};
};
