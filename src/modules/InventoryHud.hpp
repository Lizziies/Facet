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

// Live 9x3 inventory overlay showing slots 9..35 with real Minecraft item textures and stack counts.
class InventoryHud : public Module {
public:
    InventoryHud();
    bool available() const override;
    bool draws() const override;
    void onEnable() override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void readSettings() override;
    void drawText() override;
    void drawSettings() override;

private:
    struct SlotData {
        std::string id;
        int count = 0;
    };

    void tick(uintptr_t player);
    struct Sizes {
        float cell, icon, gap, pad;
    };
    Sizes sizes(float k) const;
    ImVec2 measure(float k) const;
    ImVec2 spot(ImVec2 size) const;
    void paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample) const;

    using Grid = std::array<SlotData, 27>;

    mutable std::mutex dataLock_;
    std::shared_ptr<const Grid> grid_;
    std::array<uintptr_t, 27> lastItemPtr_{};
    std::array<int, 27> lastCount_{};
    std::atomic<uint64_t> seenAt_{0};

    std::atomic<bool> slots_{true}, counts_{true}, hideEmpty_{false}, holds_{false};
    std::atomic<int> gap_{3}, color_{0};
    theme::Own own_;
    hud::Place place_{60, 160, hud::HasNumbers};
};
