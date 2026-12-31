#include "Cps.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "hook/Input.hpp"
#include "ui/Readout.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

constexpr const char* buttonModes[] = {"Left", "Left | Right", "Both added", "Right"};

unsigned clicksFor(int mode) {
    if (mode == 0) return input::clicksSoFar(0);
    if (mode == 3) return input::clicksSoFar(1);
    return input::clicksSoFar(0) + input::clicksSoFar(1);
}

int topFor(int mode, int left, int right) {
    if (mode == 0) return left;
    if (mode == 3) return right;
    if (mode == 2) return left + right;
    return std::max(left, right);
}

}

CpsDisplay::CpsDisplay()
    : Module("CPS",
             "Your clicks of the last second that reached the game, left and right apart or added up. Clicks into Facet's "
             "menu don't count.") {
    present("CPS", "HUD", "cps", "Clicks per second, left and right.");
    readout::enlist(readout::CpsSlot, {this, &place_, &layout_, [this](const readout::Sheet& s) { return measure(s); },
                                       [this](ImDrawList* d, const readout::Sheet& s, ImVec2 at, ImVec2 size, float alpha, bool) {
                                           if (!client::inGame()) example();
                                           paint(d, s, at, size, alpha);
                                       }});
}

void CpsDisplay::readSettings() {
    color_ = std::clamp(setting("color", 0), 0, int(std::size(readout::colors)) - 1);
    own_.load(settings(), "colorCustom");
    buttons_ = std::clamp(setting("buttons", 1), 0, int(std::size(buttonModes)) - 1);
    label_ = setting("label", true);
    best_ = setting("best", false);
    flash_ = setting("flash", true);
    active_ = setting("activeOnly", false);
    stay_ = std::clamp(setting("stay", 4), 1, 30);
    flashMs_ = std::clamp(setting("flashMs", 300), 40, 1500);
    readout::load(settings(), place_, layout_);
}

void CpsDisplay::onEnable() {
    input::countClicks(true);
    top_ = 0;
    lit_ = shown_ = 0.f;
    clickedAt_ = -100.0;
    seen_ = clicksFor(buttons_);
}

void CpsDisplay::onDisable() {
    input::countClicks(false);
    readout::hide(readout::CpsSlot);
}

bool CpsDisplay::draws() const {
    if (!place_.visible()) return false;
#ifdef FACET_SHOTS
    return true;
#else
    return !active_.load(std::memory_order_relaxed) || shown_ > 0.f || clicksFor(buttons_.load(std::memory_order_relaxed)) != seen_;
#endif
}

ImVec2 CpsDisplay::measure(const readout::Sheet& s) const {
    auto& parts = readout::beginParts({{"", "00"}});
    if (buttons_ == 1) parts.insert(parts.end(), {{"|", "", false, 0, false, true}, {"", "00"}});
    if (best_) parts.insert(parts.end(), {{i18n::tr("best"), "", false, 0, true}, {"", "00"}});
    return readout::rowSize(s, label_ ? layout_.name("CPS") : "", parts);
}

// clicks into the launcher are none in the game
void CpsDisplay::example() {
    left_ = 12;
    right_ = 8;
    top_ = 16;
}

void CpsDisplay::paint(ImDrawList* d, const readout::Sheet& s, ImVec2 at, ImVec2 size, float alpha) const {
    readout::plate(d, s, readout::CpsSlot, at, size, alpha, flash_ ? lit_ : 0.f);
    ImU32 color = color_ == 1 ? theme::accent2(1.f) : color_ == 2 ? theme::rgba(own_.rgb(), 1.f) : 0;
    int shown = buttons_ == 2 ? left_ + right_ : buttons_ == 3 ? right_ : left_;
    auto& parts = readout::beginParts({{std::to_string(std::min(shown, 99)), "00", true, color}});
    if (buttons_ == 1) parts.insert(parts.end(), {{"|", "", false, 0, false, true}, {std::to_string(std::min(right_, 99)), "00", true, color}});
    if (best_) parts.insert(parts.end(), {{i18n::tr("best"), "", false, 0, true}, {std::to_string(std::min(top_, 99)), "00"}});
    readout::row(d, s, at, size, alpha, label_ ? layout_.name("CPS") : "", parts);
}

void CpsDisplay::onFrame(ImDrawList* draw) {
    if (!place_.visible()) {
        readout::hide(readout::CpsSlot);
        return;
    }
    left_ = input::clicksPerSecond(0);
    right_ = input::clicksPerSecond(1);
    top_ = std::max(top_, topFor(buttons_, left_, right_));
    unsigned now = clicksFor(buttons_);
    const float dt = ImGui::GetIO().DeltaTime;
    const double time = ImGui::GetTime();
    if (now != seen_) {
        lit_ = 1.f;
        clickedAt_ = time;
    } else if (lit_ > 0.f) {
        lit_ = std::max(0.f, lit_ - dt * 1000.f / float(flashMs_));
    }
    seen_ = now;
    const bool wanted = !active_ || time - clickedAt_ < double(stay_);
    shown_ = std::clamp(shown_ + (wanted ? dt : -dt) / 0.15f, 0.f, 1.f);
    if (shown_ <= 0.f) {
        readout::hide(readout::CpsSlot);
        return;
    }
    readout::show(readout::CpsSlot, draw, shown_);
}

void CpsDisplay::drawText() {
    theme::heading("Text");
    if (layout_.alignRow(settings(), place_)) saved();
    ink("Number color", "color", readout::colors, color_, own_);
    flag("Name", label_, "label");
    if (label_ && layout_.nameRows(settings(), place_.face(), "CPS")) saved();
}

void CpsDisplay::drawSettings() {
    theme::heading("Show");
    if (pick("Buttons", "buttons", buttonModes, buttons_)) {
        top_ = 0;
        lit_ = 0.f;
        seen_ = clicksFor(buttons_);
    }
    flag("Best this session", best_, "best");
    if (best_ && theme::buttonRow("Best so far", "Reset")) top_ = 0;
    if (best_) theme::gap();
    if (layout_.unitRow(settings(), {{"best", best_}})) saved();
    flag("Flash on every click", flash_, "flash");
    flag("Only while you click", active_, "activeOnly");
    if (active_) number("Stays for", stay_, "stay", 1, 30, "%d s");
}

void CpsDisplay::drawRare() {
    if (flash_) number("Flash duration", flashMs_, "flashMs", 40, 1500, "%d ms", nullptr, &place_);
    if ((label_ || best_) && layout_.smallRow(settings())) saved();
}

static const i18n::Entry german[] = {
    {"Flash duration", "Leuchtdauer"},
    {"Clicks per second, left and right.", "Klicks pro Sekunde, links und rechts."},
    {"Buttons", "Tasten"},
    {"Left", "Links"},
    {"Left | Right", "Links | Rechts"},
    {"Both added", "Zusammen"},
    {"Right", "Rechts"},
    {"Show", "Anzeigen"},
    {"Best this session", "Bestwert dieser Sitzung"},
    {"best", "best"},
    {"Best so far", "Bestwert bisher"},
    {"Reset", "Zurücksetzen"},
    {"Flash on every click", "Bei jedem Klick aufleuchten"},
    {"Number color", "Zahlenfarbe"},
    {"Accent", "Akzentfarbe"},
    {"Your clicks of the last second that reached the game, left and right apart or added up. Clicks into Facet's menu don't "
     "count.",
     "Deine Klicks der letzten Sekunde, die im Spiel angekommen sind, links und rechts getrennt oder zusammen. Klicks in "
     "Facets Menü zählen nicht."},
    {"Only while you click", "Nur beim Klicken"},
};
static const i18n::Table table(german);
