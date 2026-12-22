#include "Cps.hpp"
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
             "Shows how often you click: the presses of the last second that reached the game, left and right apart or "
             "added up, and your best this session if you like. Clicks into the Facet menu don't count. Counting only "
             "looks at the input the game reads anyway and holds nothing back.") {
    present("CPS", "HUD", "cps", "Clicks per second, left and right.");
    hud::add({this, &place_, [this](float k) { return measure(k); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, alpha, measure(k)); }});
}

void CpsDisplay::readSettings() {
    style_ = std::clamp(setting("style", 0), 0, int(std::size(readout::styles)) - 1);
    color_ = std::clamp(setting("color", 0), 0, int(std::size(readout::colors)) - 1);
    own_.load(settings(), "colorCustom");
    buttons_ = std::clamp(setting("buttons", 1), 0, int(std::size(buttonModes)) - 1);
    label_ = setting("label", true);
    best_ = setting("best", false);
    flash_ = setting("flash", true);
    flashMs_ = std::clamp(setting("flashMs", 300), 40, 1500);
    place_.load(settings());
    layout_.load(settings());
}

void CpsDisplay::onEnable() {
    input::countClicks(true);
    top_ = 0;
    lit_ = 0.f;
    seen_ = clicksFor(buttons_);
}

void CpsDisplay::onDisable() {
    input::countClicks(false);
    readout::took(readout::CpsSlot, 0.f);
}

ImVec2 CpsDisplay::measure(float k) const {
    auto& parts = readout::beginParts({{"", "00"}});
    if (buttons_ == 1) parts.insert(parts.end(), {{"|", "", false, 0, false, true}, {"", "00"}});
    if (best_) parts.insert(parts.end(), {{i18n::tr("best"), "", false, 0, true}, {"", "00"}});
    return readout::rowSize(k, layout_, label_ ? "CPS" : "", parts, place_.numberMul(), place_.textMul());
}

ImVec2 CpsDisplay::spot(ImVec2) const { return readout::corner(readout::CpsSlot); }

void CpsDisplay::paint(ImDrawList* d, ImVec2 at, float k, float alpha, ImVec2 size) {
    auto style = readout::Style(style_.load());
    bool right = readout::onRight(at, size);
    readout::back(d, at, {at.x + size.x, at.y + size.y}, k, alpha, style, right, flash_ ? lit_ : 0.f, place_.numberMul(),
                  place_.textMul());
    ImU32 color = color_ == 1 ? theme::accent2(1.f) : color_ == 2 ? theme::rgba(own_.rgb(), 1.f) : 0;
    int shown = buttons_ == 2 ? left_ + right_ : buttons_ == 3 ? right_ : left_;
    auto& parts = readout::beginParts({{std::to_string(std::min(shown, 99)), "00", true, color}});
    if (buttons_ == 1) parts.insert(parts.end(), {{"|", "", false, 0, false, true}, {std::to_string(std::min(right_, 99)), "00", true, color}});
    if (best_) parts.insert(parts.end(), {{i18n::tr("best"), "", false, 0, true}, {std::to_string(std::min(top_, 99)), "00"}});
    readout::row(d, at, size.x, k, alpha, style, right, layout_, label_ ? "CPS" : "", parts, place_.numberMul(),
                 place_.textMul());
}

void CpsDisplay::onFrame(ImDrawList* draw) {
    if (!place_.visible()) {
        readout::took(readout::CpsSlot, 0.f);
        return;
    }
    left_ = input::clicksPerSecond(0);
    right_ = input::clicksPerSecond(1);
    top_ = std::max(top_, topFor(buttons_, left_, right_));
    unsigned now = clicksFor(buttons_);
    if (now != seen_) lit_ = 1.f;
    else if (lit_ > 0.f) lit_ = std::max(0.f, lit_ - ImGui::GetIO().DeltaTime * 1000.f / float(flashMs_));
    seen_ = now;
    float k = place_.scale();
    ImVec2 size = measure(k);
    int from = draw->VtxBuffer.Size;
    paint(draw, place_.at(size, spot(size)), k, 1.f, size);
    hud::dim(draw, from, place_.opacity);
    readout::took(readout::CpsSlot, place_.moved() ? 0.f : size.y);
}

void CpsDisplay::drawSettings() {
    auto toggle = [&](const char* label, std::atomic<bool>& v, const char* key) {
        bool on = v;
        if (!theme::toggleRow(label, on)) return;
        v = !on;
        settings()[key] = !on;
        saved();
    };
    auto pick = [&](const char* id, std::span<const char* const> labels, std::atomic<int>& v, const char* key) {
        int picked = v;
        if (!theme::chips(id, labels, picked)) return;
        v = picked;
        settings()[key] = picked;
        saved();
    };
    hud::settings(place_);
    theme::heading("Buttons");
    int previousMode = buttons_;
    pick("buttons", buttonModes, buttons_, "buttons");
    if (previousMode != buttons_) {
        top_ = 0;
        lit_ = 0.f;
        seen_ = clicksFor(buttons_);
    }
    theme::heading("Show");
    toggle("CPS label", label_, "label");
    toggle("Best this session", best_, "best");
    if (best_) {
        float width = ImGui::GetContentRegionAvail().x;
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImVec2 box = theme::buttonSize(i18n::tr("Reset"));
        theme::rowLabel("Best so far", box.y);
        ImGui::SetCursorScreenPos({p.x + width - box.x - 1.f, p.y});
        if (theme::button("Reset")) top_ = 0;
    }
    toggle("Flash on every click", flash_, "flash");
    int fade = flashMs_;
    if (flash_ && hud::slider(place_, "Flash duration", &fade, 40, 1500, "%d ms")) {
        flashMs_ = fade;
        settings()["flashMs"] = fade;
        saved();
    }
    theme::heading("Look");
    pick("style", readout::styles, style_, "style");
    int picked = color_;
    if (theme::ownChips("color", readout::colors, picked, own_)) {
        color_ = picked;
        settings()["color"] = picked;
        if (picked == int(std::size(readout::colors)) - 1) own_.store(settings(), "colorCustom");
        saved();
    }
    theme::heading("Layout");
    if (layout_.settings(settings(), label_, best_)) saved();
}

static const i18n::Entry german[] = {
    {"Flash duration", "Leuchtdauer"},
    {"Clicks per second, left and right.", "Klicks pro Sekunde, links und rechts."},
    {"Shows how often you click: the presses of the last second that reached the game, left and right apart or "
     "added up, and your best this session if you like. Clicks into the Facet menu don't count. Counting only "
     "looks at the input the game reads anyway and holds nothing back.",
     "Zeigt, wie oft du klickst: die Klicks der letzten Sekunde, die im Spiel angekommen sind, links und rechts "
     "getrennt oder zusammen, und auf Wunsch deinen Bestwert in dieser Sitzung. Klicks ins Facet-Menü zählen nicht. Das "
     "Zählen schaut nur auf die Eingaben, die das Spiel sowieso liest, und hält nichts zurück."},
    {"Buttons", "Tasten"},
    {"Left", "Links"},
    {"Left | Right", "Links | Rechts"},
    {"Both added", "Zusammen"},
    {"Right", "Rechts"},
    {"Show", "Anzeigen"},
    {"CPS label", "CPS-Beschriftung"},
    {"Best this session", "Bestwert dieser Sitzung"},
    {"best", "best"},
    {"Best so far", "Bestwert bisher"},
    {"Reset", "Zurücksetzen"},
    {"Flash on every click", "Bei jedem Klick aufleuchten"},
    {"Look", "Aussehen"},
    {"Layout", "Anordnung"},
    {"Bar", "Balken"},
    {"Text only", "Nur Text"},
    {"White", "Weiß"},
    {"Accent", "Akzent"},
};
static const i18n::Table table(german);
