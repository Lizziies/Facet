#pragma once

#include "Module.hpp"
#include "core/GameKeys.hpp"
#include "core/Locale.hpp"
#include "ui/Hud.hpp"
#include "ui/Theme.hpp"

#include <array>
#include <atomic>

class Keystrokes : public Module {
public:
    Keystrokes();
    bool draws() const override { return place_.visible(); }
    void onEnable() override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void work() override;
    void readSettings() override;
    void drawText() override;
    void drawSettings() override;
    void drawRare() override;

private:
    struct Labels {
        gamekeys::Keys keys;
        locale::Code language = locale::Code::Auto;
        std::array<std::string, 6> text;
    };
    enum Key : size_t { Forward, Left, Back, Right, MouseLeft, MouseRight, Jump, Sneak, Sprint, Keys };
    struct Cell {
        Key key;
        ImVec2 at, size;
    };
    struct Board {
        std::array<Cell, 9> cells;
        size_t count = 0;
        ImVec2 size{};
    };
    Board board(float k) const;
    ImVec2 measure(float k) const { return board(k).size; }
    ImVec2 spot() const;
    int between() const;
    float factor(float k) const;
    const Labels& labels() const;
    void paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample) const;

    std::atomic<bool> mouse_{true};
    std::atomic<bool> cps_{true};
    std::atomic<bool> walk_{true}, space_{true}, moves_{false}, buttons_{true};
    std::atomic<int> pressed_{1}, gap_{-1}, layout_{0}, faces_{0}, lights_{0}, letters_{0};
    theme::Own own_, letterOwn_;
    std::atomic<int> keyFade_{160}, clickFade_{300};
    std::array<unsigned, 2> lastPress_{};
    std::array<float, Keys> lit_{};
    uint64_t readAt_ = 0;
    mutable Labels labels_;
    hud::Place place_{60, 180};
};
