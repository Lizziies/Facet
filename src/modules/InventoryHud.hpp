#pragma once

#include "Module.hpp"
#include "ui/Hud.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

// Live 9x3 inventory overlay showing slots 9..35 with real Minecraft item textures and stack counts.
class InventoryHud : public Module {
public:
    InventoryHud();
    bool available() const override;
    bool draws() const override;
    void onFrame(ImDrawList* draw) override;
    void readSettings() override;
    void drawSettings() override;

private:
    struct SlotData {
        std::string id;
        int count = 0;
    };

    void tick(uintptr_t player);
    ImVec2 measure(float k) const;
    ImVec2 spot(ImVec2 size) const;
    void paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample) const;

    mutable std::mutex dataLock_;
    std::array<SlotData, 27> grid_{};
    std::array<uintptr_t, 27> lastItemPtr_{};
    std::array<int, 27> lastCount_{};
    std::atomic<uint64_t> seenAt_{0};

    hud::Place place_{60, 160, hud::HasNumbers};
};
