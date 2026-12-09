#include "Crystal.hpp"
#include "core/Lang.hpp"
#include "game/Game.hpp"
#include "game/World.hpp"
#include "ui/Hud.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <format>

CrystalOptimizer::CrystalOptimizer()
    : Module("Crystal Optimizer",
             "A crystal you hit disappears for you right away instead of waiting for the server. Your next right click "
             "lands on the free block, so you crystal faster by your ping. Nothing extra is sent.") {
    present("Crystal Optimizer", "Crystal", "crystal", "Hit crystals vanish at once, so your next one lands sooner.");
    wait_ = std::clamp(setting("wait", 400), 100, 1500);
    warning_ = "Some servers count crystal optimizers as an advantage. Only use it where the rules allow it.";
    game::onAttack([this](const game::Ref& e) {
        if (!enabled() || !game::isCrystal(e)) return;
        if (game::hide(e, wait_)) hits_++;
    });
}

bool CrystalOptimizer::available() const { return game::attackHooked() && world::hooked(); }

void CrystalOptimizer::onDisable() { game::unhideAll(); }

void CrystalOptimizer::drawSettings() {
    int wait = wait_;
    if (theme::slider("Max wait", &wait, 100, 1500, "%d ms")) {
        wait_ = wait;
        settings()["wait"] = wait;
        saved();
    }
    theme::hint("How long a hit crystal stays hidden if the server doesn't remove it. A bit more than your ping is right.");
    ImGui::Spacing();
    theme::stat("Crystals removed instantly", std::to_string(hits_.load()));
    theme::stat("Hidden right now", std::to_string(game::hiddenCount()));
}

CrystalTempo::CrystalTempo()
    : Module("Crystal Tempo",
             "Shows how many crystals you break per second, plus your best. Good for practice, so you see if you're "
             "getting faster.") {
    present("Crystal CPS", "Crystal", "cps", "Crystals you break per second, plus your best.");
    auto& s = settings();
    old_ = {std::clamp(config::read(s, "x", 0.02f), 0.f, 1.f), std::clamp(config::read(s, "y", 0.46f), 0.f, 1.f)};
    place_.load(s);
    game::onAttack([this](const game::Ref& e) {
        if (enabled() && game::isCrystal(e)) hit();
    });
    hud::add({"Crystal CPS", &place_, [this] { return available(); }, [this] { return enabled(); }, [] { return ui::scale(); },
              [this](float) { return measure({9, 12, 340}); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float, float alpha) { paint(d, at, {9, 12, 340}, alpha); },
              [this] {
                  place_.store(settings());
                  saved();
              }});
}

bool CrystalTempo::available() const { return game::attackHooked(); }

void CrystalTempo::hit() {
    std::scoped_lock g(lock_);
    double t = GetTickCount64() / 1000.0;
    times_.push_back(t);
    while (!times_.empty() && t - times_.front() > 1.0) times_.pop_front();
    best_ = std::max(best_, int(times_.size()));
    total_++;
}

CrystalTempo::Counts CrystalTempo::counts() {
    std::scoped_lock g(lock_);
    double t = GetTickCount64() / 1000.0;
    while (!times_.empty() && t - times_.front() > 1.0) times_.pop_front();
    int now = int(times_.size());
    best_ = std::max(best_, now);
    return {now, best_, total_};
}

ImVec2 CrystalTempo::measure(const Counts& c) const {
    float scale = ui::scale();
    std::string big = std::format("{}", c.now);
    std::string small = i18n::fmt("Crystals/s   Best {}   Total {}", c.best, c.total);
    ImVec2 bigText = theme::bold()->CalcTextSizeA(30.f * scale, FLT_MAX, 0.f, big.c_str());
    ImVec2 smallText = theme::regular()->CalcTextSizeA(13.f * scale, FLT_MAX, 0.f, small.c_str());
    float pad = std::round(12.f * scale);
    return {std::round(std::max(bigText.x, smallText.x) + pad * 2.f), std::round(bigText.y + smallText.y + pad * 1.4f)};
}

ImVec2 CrystalTempo::spot(ImVec2) const {
    auto& io = ImGui::GetIO();
    return {old_.x * io.DisplaySize.x, old_.y * io.DisplaySize.y};
}

void CrystalTempo::paint(ImDrawList* draw, ImVec2 p, const Counts& c, float alpha) const {
    float scale = ui::scale();
    std::string big = std::format("{}", c.now);
    std::string small = i18n::fmt("Crystals/s   Best {}   Total {}", c.best, c.total);
    float bigSize = 30.f * scale, smallSize = 13.f * scale;
    ImVec2 bigText = theme::bold()->CalcTextSizeA(bigSize, FLT_MAX, 0.f, big.c_str());
    float pad = std::round(12.f * scale);
    ImVec2 size = measure(c), q{p.x + size.x, p.y + size.y};
    float round = std::round(8.f * scale);
    draw->AddRectFilled(p, q, theme::panel(0.86f * alpha), round);
    draw->AddRect(p, q, theme::muted(0.24f * alpha), round, 0, 1.f);
    float top = p.y + std::round(pad * 0.5f);
    draw->AddText(theme::bold(), bigSize, {p.x + pad, top}, theme::text(alpha), big.c_str());
    draw->AddText(theme::regular(), smallSize, {p.x + pad, std::round(top + bigText.y)}, theme::muted(alpha), small.c_str());
}

void CrystalTempo::onFrame(ImDrawList* draw) {
    Counts c = counts();
    ImVec2 size = measure(c);
    int from = draw->VtxBuffer.Size;
    paint(draw, place_.at(size, spot(size)), c, 1.f);
    hud::dim(draw, from, place_.opacity);
}

void CrystalTempo::drawSettings() {
    if (hud::settings(place_)) {
        place_.store(settings());
        saved();
    }
    ImGui::Spacing();
    if (theme::button("Reset best")) {
        std::scoped_lock g(lock_);
        best_ = 0;
        total_ = 0;
        times_.clear();
    }
}

static const i18n::Entry german[] = {
    {"Hit crystals vanish at once, so your next one lands sooner.", "Getroffene Crystals verschwinden sofort, dein nächster sitzt früher."},
    {"Crystals you break per second, plus your best.", "Crystals pro Sekunde, dazu dein Bestwert."},
    {"A crystal you hit disappears for you right away instead of waiting for the server. Your next right click "
     "lands on the free block, so you crystal faster by your ping. Nothing extra is sent.",
     "Ein getroffener Crystal verschwindet bei dir sofort, statt auf den Server zu warten. Dein nächster Rechtsklick trifft "
     "gleich den freien Block, so crystallst du um deinen Ping schneller. Es wird nichts zusätzlich gesendet."},
    {"Some servers count crystal optimizers as an advantage. Only use it where the rules allow it.",
     "Manche Server werten Crystal-Optimierer als Vorteil. Nur nutzen, wo die Regeln es erlauben."},
    {"Max wait", "Höchstens warten"},
    {"How long a hit crystal stays hidden if the server doesn't remove it. A bit more than your ping is right.",
     "So lange bleibt ein getroffener Crystal versteckt, falls der Server ihn nicht entfernt. Etwas mehr als dein Ping ist richtig."},
    {"Crystals removed instantly", "Crystals sofort entfernt"},
    {"Hidden right now", "Gerade versteckt"},
    {"Shows how many crystals you break per second, plus your best. Good for practice, so you see if you're getting faster.",
     "Zeigt, wie viele Crystals du pro Sekunde zerschlägst, dazu deinen Bestwert. Gut zum Üben, damit du siehst, ob du schneller wirst."},
    {"Crystals/s   Best {}   Total {}", "Crystals/s   Best {}   Gesamt {}"},
    {"Reset best", "Bestwert zurücksetzen"},
};
static const i18n::Table table(german);
