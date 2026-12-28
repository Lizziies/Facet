#pragma once

#include "Module.hpp"
#include "ui/Hud.hpp"
#include "ui/Kept.hpp"
#include "ui/Theme.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

class ModuleList : public Module {
public:
    ModuleList();
    bool draws() const override { return place_.visible(); }
    void onFrame(ImDrawList* draw) override;
    void drawText() override;
    void drawSettings() override;
    void drawRare() override;
    void readSettings() override;

private:
    struct Row {
        const Module* module;
        size_t index;
        std::string text, key;
        float textW, width;
        ImU32 hue;
    };
    struct Sizes {
        look::Type type, side;
        float rowH, gap, padX, padY, mark, markH, markGap;
        bool boxed, joined;
    };

    bool listed(const Module* m) const;
    int color(bool boxed) const;
    int markOf(bool joined) const;
    Sizes sizes(float k) const;
    const std::vector<Row>& rows(const Sizes& z) const;
    size_t most(const Sizes& z, float k) const;
    std::string more(size_t left) const;
    ImVec2 measure(float k) const { return measure(sizes(k), k); }
    ImVec2 measure(const Sizes& z, float k) const;
    uint64_t print(const Sizes& z, ImVec2 at, ImVec2 size, float k) const;
    ImVec2 spot(ImVec2 size) const;
    void paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool live) const;

    std::atomic<bool> wordmark_{true}, helpers_{false}, displays_{true}, keys_{false};
    std::atomic<int> order_{0}, color_{-1}, join_{-1}, mark_{-1}, letters_{0}, most_{0};
    theme::Own own_;
    std::vector<std::string> hidden_;
    unsigned changed_ = 0;
    std::vector<float> shown_;
    mutable std::vector<Row> rows_;
    mutable uint64_t rowsFor_ = 0;
    Kept kept_;
    hud::Place place_{70, 160, hud::HasText, look::Boxes | look::Lines};
};
