#pragma once

#include "Module.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

// Totems (and, if wanted, the other crystal items) glow in every item slot the game draws: hotbar, inventory,
// offhand, chests. It hooks the renderer behind each slot, so it follows any screen layout and GUI scale.
class ItemGlow : public Module {
public:
    enum Kind { Totem, Crystal, Anchor, Glowstone, Obsidian, KindCount };
    enum Style { Glow, Frame, Fill };

    struct Slot {
        float x, y, w, h, px;
        int kind;
    };

    explicit ItemGlow(const Module& offhandWarning);
    ~ItemGlow() override;
    bool available() const override;
    bool draws() const override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void drawSettings() override;

    bool wants(int kind) const { return kind >= 0 && kind < KindCount && on_[kind]; }
    bool tracksOffhand() const { return offhandWarning_.enabled(); }
    void add(const Slot& s);

private:
    void paint(ImDrawList* draw, const Slot& s, ImU32 color, float t) const;
    void preview();
    void kindRow(int kind);
    void save();

    const Module& offhandWarning_;
    std::array<std::atomic<bool>, KindCount> on_{};
    std::array<std::atomic<int>, KindCount> color_{};
    std::atomic<int> style_{Glow};
    std::atomic<int> strength_{80};
    std::atomic<bool> pulse_{true};
    std::atomic<bool> sparkle_{false};

    std::mutex lock_;
    std::vector<Slot> pending_, shown_;
    std::atomic<bool> hasSlots_{false};
    int emptyFrames_ = 0;
};

// Where the game drew totems a moment ago, for modules that point at a slot. Only slots drawn while the game had the
// mouse count, so the HUD and not an open inventory.
namespace slots {

struct Seen {
    float x, y, w, h;
};

std::vector<Seen> recentTotems();
// the GUI scale the slot hook saw last, 0 before any slot was drawn
float guiScale();

}
