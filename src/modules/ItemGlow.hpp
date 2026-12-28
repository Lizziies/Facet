#pragma once

#include "Module.hpp"
#include "ui/Theme.hpp"

#include <array>
#include <string_view>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

// Totems (and, if wanted, the other crystal items) glow in every item slot the game draws: hotbar, inventory,
// offhand, chests. It hooks the renderer behind each slot, so it follows any screen layout and GUI scale.
class ItemGlow : public Module {
public:
    enum Kind { Totem, Crystal, Anchor, Glowstone, Obsidian, KindCount };
    // items the slot hook only takes icons of (for Item Counter), numbered after the ones that can glow
    enum IconKind { Pearl = KindCount, GoldenApple, EnchantedApple, XpBottle, Arrow, Firework, WindCharge, Cobweb, IconCount };
    static int iconKind(std::string_view name);
    enum Style { Glow, Frame, Fill };

    struct Slot {
        float x, y, w, h, px;
        int kind;
    };

    ItemGlow();
    ~ItemGlow() override;
    bool available() const override;
    // the slot hook is in and can tell where each item is, for Totem Lock
    static bool slotsReadable();
    bool draws() const override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void drawSettings() override;
    void preview() override;
    void readSettings() override;

    bool wants(int kind) const;
    void add(const Slot& s);

private:
    void paint(ImDrawList* draw, const Slot& s, unsigned rgb, float t) const;
    void slots(ImDrawList* d, ImVec2 from, ImVec2 to, float sc);
    void kindRow(int kind);
    void save();

    std::array<std::atomic<bool>, IconCount> on_{};
    // a swatch, or the kind's own colour after the last one
    std::array<std::atomic<int>, IconCount> color_{};
    std::array<theme::Own, IconCount> own_{};
    unsigned colorOf(int kind) const;
    std::atomic<int> style_{Glow};
    std::atomic<int> strength_{80};
    std::atomic<bool> pulse_{true};
    std::atomic<int> where_{0}, speed_{100}, width_{100};

    std::mutex lock_;
    std::vector<Slot> pending_, shown_;
    std::atomic<bool> hasSlots_{false};
    int emptyFrames_ = 0;
};
