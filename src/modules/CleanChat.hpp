#pragma once

#include "Module.hpp"
#include "ui/Hud.hpp"

#include <atomic>
#include <string>
#include <string_view>

// Clean Chat Tab in the Facet look: optional timestamps (HH:MM / HH:MM:SS), stacking identical lines (xN),
// 1-click copy, live search, keyword highlight, and full visual customization (text size, spacing, background
// opacity, rounding, border, accent bar, shadow, Minecraft color toggle).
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
    void drawSettings() override;

private:
    ImVec2 measure(float k) const;
    ImVec2 spot(ImVec2 size) const;
    void paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample);
    void save();

    std::atomic<bool> hideVanilla_{true};
    std::atomic<bool> timestamps_{true};
    std::atomic<bool> showSeconds_{false};
    std::atomic<bool> stack_{true};
    std::atomic<bool> keepColors_{true};
    std::atomic<bool> showAccentBar_{true};
    std::atomic<bool> showBorder_{true};
    std::atomic<bool> textShadow_{true};
    std::atomic<int> maxLines_{10};
    std::atomic<int> fadeSec_{12};
    std::atomic<int> widthPx_{380};
    std::atomic<int> textSize_{14};    // 10..20 px
    std::atomic<int> lineGap_{2};      // 0..8 px
    std::atomic<int> bgOpacity_{72};   // 0..100 %
    std::atomic<int> rounding_{0};     // 0..10 px
    char highlightBuf_[48]{};
    hud::Place place_{70, 160, hud::HasBoth};
};

namespace cleanchat {

// Removes Minecraft §-formatting codes cleanly (used for clipboard copy, search, and unit tests).
std::string stripFormat(std::string_view text);

}
