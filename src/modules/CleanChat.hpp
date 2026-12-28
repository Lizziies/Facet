#pragma once

#include "Module.hpp"
#include "ui/Hud.hpp"
#include "ui/Theme.hpp"

#include <array>
#include <atomic>
#include <string>
#include <string_view>
#include <vector>

class CleanChat : public Module {
public:
    CleanChat();
    ~CleanChat() override;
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
    struct Sizes {
        look::Type text, time;
        float line, padX, padY;
    };
    Sizes sizes(float k) const;
    ImVec2 measure(float k) const;
    ImVec2 spot(ImVec2 size) const;
    struct Piece {
        std::string text;
        unsigned rgb;
        float x;
    };
    struct Line {
        std::vector<Piece> pieces;
        size_t entry;
        bool first;
    };
    struct Note {
        std::string time, badge;
        unsigned long long at = 0;
        float indent = 0.f, badgeWide = 0.f;
        bool marked = false;
    };
    struct Paper {
        uint64_t revision = 0;
        std::array<float, 6> sizes{};
        ImFont *text = nullptr, *time = nullptr;
        int limit = 0;
        bool stamps = false, seconds = false;
        std::vector<Note> notes;
        std::vector<Line> lines;
    };
    void compose(Paper& paper, const Sizes& z, float k, bool sample) const;
    void paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample);
    void applied() override;
    void words();
    void history();

    std::atomic<bool> hideVanilla_{true};
    std::atomic<bool> timestamps_{true};
    std::atomic<bool> showSeconds_{false};
    std::atomic<bool> stack_{true};
    std::atomic<bool> keepColors_{true};
    std::atomic<int> maxLines_{10};
    std::atomic<int> fadeSec_{12};
    std::atomic<int> widthPx_{380};
    std::atomic<int> textSize_{14}, lineGap_{2}, markColor_{0};
    std::atomic<bool> newestFirst_{false}, markSound_{false};
    char markBuf_[96]{}, hideBuf_[96]{};
    theme::Own markOwn_;
    Paper paper_;
    hud::Place place_{70, 160, hud::HasBoth};
};

namespace cleanchat {

std::string stripFormat(std::string_view text);

}
