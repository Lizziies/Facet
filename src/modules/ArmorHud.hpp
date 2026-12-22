#pragma once

#include "Module.hpp"
#include "ui/Hud.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

// Displays worn armor (and optional offhand/mainhand) with real Minecraft item textures and live durability bars/numbers.
class ArmorHud : public Module {
public:
    ArmorHud();
    bool available() const override;
    bool draws() const override;
    void onFrame(ImDrawList* draw) override;
    void readSettings() override;
    void drawSettings() override;

private:
    struct Piece {
        std::string id;
        int cur = 0, max = 0;
        bool valid = false;
    };

    void tick(uintptr_t player);
    ImVec2 measure(float k) const;
    float textWidth(float k) const;
    ImVec2 spot(ImVec2 size) const;
    void paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample) const;
    void save();

    mutable std::mutex dataLock_;
    std::array<Piece, 4> pieces_{};
    std::atomic<uint64_t> seenAt_{0};

    std::atomic<int> layout_{0}; // 0 Vertical, 1 Horizontal
    std::atomic<int> mode_{1};   // 0 Bar only, 1 Percent, 2 Points
    std::atomic<bool> showBar_{true};
    hud::Place place_{65, 190, hud::HasNumbers};
};
