#pragma once

#include "Module.hpp"
#include "ui/Hud.hpp"
#include "ui/Theme.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

// Displays worn armor (and optional offhand/mainhand) with real Minecraft item textures and live durability bars/numbers.
class ArmorHud : public Module {
public:
    ArmorHud();
    bool available() const override;
    bool draws() const override;
    void onEnable() override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void readSettings() override;
    void drawText() override;
    void drawSettings() override;
    void drawRare() override;

private:
    struct Piece {
        std::string id;
        int cur = 0, max = 0;
        bool valid = false;
        bool operator==(const Piece&) const = default;
    };

    static constexpr size_t worn = 4, slots = 6;
    using Pieces = std::array<Piece, slots>;

    void tick(uintptr_t player);
    Pieces pieces(bool sample) const;
    std::shared_ptr<const Pieces> livePieces() const;
    static int cells(const Pieces& list);
    ImVec2 room(float k, int cells) const;
    struct Sizes {
        float icon, pad, gap, bar, text;
        look::Type type;
        ImVec2 cell;
    };
    Sizes sizes(float k) const;
    ImVec2 measure(float k) const;
    ImVec2 spot(ImVec2 size) const;
    void paint(ImDrawList* d, ImVec2 at, float k, float alpha, const Pieces& list) const;
    ImU32 stateOf(float share) const;

    mutable std::mutex dataLock_;
    std::shared_ptr<const Pieces> pieces_;
    Pieces lastPieces_{};
    bool hasPieces_ = false;
    std::atomic<uint64_t> seenAt_{0};
    std::atomic<int> lowest_{100};

    std::atomic<int> layout_{0}; // 0 Vertical, 1 Horizontal
    std::atomic<int> mode_{1};   // 0 Bar only, 1 Percent, 2 Points
    std::atomic<bool> showBar_{true};
    std::atomic<bool> hand_{false}, offhand_{false};
    std::atomic<int> color_{0}, gap_{5}, below_{100}, amber_{50}, red_{22};
    theme::Own own_;
    hud::Place place_{65, 190, hud::HasNumbers};
};
