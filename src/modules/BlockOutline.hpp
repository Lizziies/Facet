#pragma once

#include "Module.hpp"
#include "ui/Theme.hpp"

#include <atomic>

class BlockOutline : public Module {
public:
    BlockOutline();
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;
    void preview() override;

private:
    ImVec4 color() const;
    void applied() override { sync(); }
    void sync();
    void tick(uintptr_t player);

    std::atomic<int> swatch_{0};
    std::atomic<bool> rainbow_{false};
    std::atomic<bool> hideVanilla_{true};
    std::atomic<int> opacity_{90};
    std::atomic<int> thickness_{1}, fill_{0}, pace_{100};
    std::atomic<bool> shaped_{true}, armed_{true}, ownFill_{false};
    std::atomic<int> fillSwatch_{4};
    theme::Own own_, fillOwn_;
    uintptr_t held_ = 0;
    int heldFor_ = 0;
    bool weapon_ = false;
};
