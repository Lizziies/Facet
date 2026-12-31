#include "HitDisplays.hpp"
#include "core/Lang.hpp"
#include "ui/Ui.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace {

constexpr const char* digitModes[] = {"3.1", "3.08", "3.084"};
enum Color { White, Accent, ByValue, Custom };

float approach(float from, float to, float step) { return from < to ? std::min(to, from + step) : std::max(to, from - step); }

std::string fixed(float v, int digits) { return v < 0.f ? "-" : std::format("{:.{}f}", v, digits); }

}

HitDisplay::HitDisplay(std::string name, std::string about, const char* label, readout::Slot slot)
    : Module(std::move(name), std::move(about)), label_(label), slot_(slot) {
    readout::enlist(slot_, {this, &place_, &layout_, [this](const readout::Sheet& s) { return measure(s); },
                            [this](ImDrawList* d, const readout::Sheet& s, ImVec2 at, ImVec2 size, float alpha, bool asSample) {
                                paint(d, s, at, size, alpha, asSample ? sample() : hits::now(mobs_));
                            }});
}

void HitDisplay::readSettings() {
    color_ = std::clamp(setting("color", int(White)), 0, int(Custom));
    own_.load(settings(), "colorCustom");
    named_ = setting("label", true);
    flash_ = setting("flash", true);
    mobs_ = setting("mobs", true);
    flashMs_ = std::clamp(setting("flashMs", 350), 40, 1500);
    fightOnly_ = setting("fightOnly", false);
    stay_ = std::clamp(setting("stay", 6), 1, 30);
    readout::load(settings(), place_, layout_);
    readOwn();
}

bool HitDisplay::available() const {
#ifdef FACET_SHOTS
    return true;
#else
    return hits::available();
#endif
}

void HitDisplay::onEnable() {
    hits::use(true);
    lit_ = shown_ = 0.f;
    seenSeq_ = ~0u;
}

void HitDisplay::onDisable() {
    hits::use(false);
    readout::hide(slot_);
}

bool HitDisplay::draws() const {
    if (!place_.visible()) return false;
#ifdef FACET_SHOTS
    return true;
#else
    if (!canHide() || shown_ > 0.f) return true;
    return hits::eventSeq(mobs_.load(std::memory_order_relaxed)) != seenSeq_;
#endif
}

ImU32 HitDisplay::shade(ImU32 value) const {
    switch (color_) {
    case Accent: return theme::accent2(1.f);
    case ByValue: return value;
    case Custom: return theme::rgba(own_.rgb(), 1.f);
    default: return 0;
    }
}

void HitDisplay::unitRow(std::initializer_list<std::pair<const char*, bool>> words) {
    if (layout_.unitRow(settings(), words)) saved();
}

ImVec2 HitDisplay::measure(const readout::Sheet& s) const {
    auto& all = readout::beginParts();
    parts(all, nullptr);
    return readout::rowSize(s, named_ ? layout_.name(i18n::tr(label_)) : "", all);
}

void HitDisplay::paint(ImDrawList* d, const readout::Sheet& s, ImVec2 at, ImVec2 size, float alpha, const hits::Numbers& n) const {
    readout::plate(d, s, slot_, at, size, alpha, flash_ ? lit_ : 0.f);
    auto& all = readout::beginParts();
    parts(all, &n);
    readout::row(d, s, at, size, alpha, named_ ? layout_.name(i18n::tr(label_)) : "", all);
}

void HitDisplay::onFrame(ImDrawList* draw) {
    const bool withMobs = mobs_.load(std::memory_order_relaxed);
    const uint32_t seq = hits::eventSeq(withMobs);
    const hits::Numbers n = hits::now(withMobs);
    seenSeq_ = seq;
    const float dt = ImGui::GetIO().DeltaTime;
    const unsigned long long at = changedAt(n);
    if (at != seen_) lit_ = std::exchange(seen_, at) < at ? 1.f : 0.f;
    else lit_ = std::max(0.f, lit_ - dt * 1000.f / float(flashMs_));
    const bool fighting = at && GetTickCount64() - at < ULONGLONG(stay_) * 1000;
    shown_ = approach(shown_, (!fightOnly_ || fighting) && wanted(n) ? 1.f : 0.f, dt / 0.15f);
    if (shown_ <= 0.f || !place_.visible()) {
        readout::hide(slot_);
        return;
    }
    readout::show(slot_, draw, shown_);
}

void HitDisplay::drawText() {
    theme::heading("Text");
    if (layout_.alignRow(settings(), place_)) saved();
    const char* const colors[] = {"Normal", "Accent", byValue(), "Custom"};
    ink("Number color", "color", colors, color_, own_);
    if (color_ == ByValue) valueSettings();
    unitSettings();
    flag("Name", named_, "label");
    if (named_ && layout_.nameRows(settings(), place_.face(), i18n::tr(label_))) saved();
}

void HitDisplay::drawSettings() {
    theme::heading("Show");
    ownSettings();
    flag("Hits on animals and mobs too", mobs_, "mobs", "Off, only hits on players count.");
    flag("Light up on every hit", flash_, "flash");
    flag("Only during a fight", fightOnly_, "fightOnly");
    if (fightOnly_) number("Stays for", stay_, "stay", 1, 30, "%d s");
}

void HitDisplay::drawRare() {
    rareSettings();
    if (flash_) number("Flash duration", flashMs_, "flashMs", 40, 1500, "%d ms", nullptr, &place_);
    if (layout_.smallRow(settings())) saved();
}

ReachDisplay::ReachDisplay()
    : HitDisplay("Reach",
                 "From how far away you hit your target, as the game itself measured it. It only reads your hits and "
                 "changes nothing about your reach.",
                 "Reach", readout::ReachSlot) {
    present("Reach", "HUD", "reach", "How far away your last hit was.");
}

void ReachDisplay::readOwn() {
    digits_ = std::clamp(setting("digits", 1), 0, int(std::size(digitModes)) - 1);
    average_ = setting("average", false);
    best_ = setting("best", false);
    good_ = std::clamp(setting("good", 2.6f), 1.5f, 3.f);
}

hits::Numbers ReachDisplay::sample() const {
    hits::Numbers n;
    n.reach = 2.874f;
    n.reachAverage = 2.613f;
    n.reachBest = 3.f;
    return n;
}

void ReachDisplay::parts(std::vector<readout::Part>& out, const hits::Numbers* n) const {
    const int digits = digits_ + 1;
    const std::string widest = fixed(0.f, digits);
    auto text = [&](float v) { return n ? fixed(std::min(v, 9.999f), digits) : std::string(); };
    const float r = n ? n->reach : -1.f;
    out.push_back({text(r), widest, true, shade(r < 0.f ? 0 : r >= good_ ? theme::good(1.f) : r >= good_ - 0.8f ? theme::amber(1.f) : theme::bad(1.f))});
    if (average_) out.insert(out.end(), {{"ø", "", false, 0, true}, {text(n ? n->reachAverage : 0.f), widest}});
    if (best_) out.insert(out.end(), {{i18n::tr("best"), "", false, 0, true}, {text(n ? n->reachBest : 0.f), widest}});
}

void ReachDisplay::ownSettings() {
    flag("Average of the last ten", average_, "average");
    flag("Longest this session", best_, "best");
    if (best_ && theme::buttonRow("Best so far", "Reset")) hits::forgetBest(hits::Reach);
    if (best_) theme::gap();
    unitRow({{"ø", average_}, {"best", best_}});
}

void ReachDisplay::rareSettings() { pick("Decimals", "digits", digitModes, digits_); }

void ReachDisplay::valueSettings() {
    real("Green from", good_, "good", 1.5f, 3.f, 0.1f, 2.6f, "%.1f blocks", "Yellow down to 0.8 blocks less, red below.");
}

ComboDisplay::ComboDisplay()
    : HitDisplay("Combo",
                 "The hits you land in a row. Only hits the server confirms count.",
                 "Combo", readout::ComboSlot) {
    present("Combo", "HUD", "combo", "Your landed hits in a row.");
}

void ComboDisplay::readOwn() {
    endWhenHurt_ = setting("endWhenHurt", true);
    pause_ = std::clamp(setting("pause", 3), 1, 10);
    from_ = std::clamp(setting("from", 0), 0, 10);
    best_ = setting("best", false);
    if (enabled()) sync();
}

void ComboDisplay::sync() { hits::comboRules(endWhenHurt_, pause_ * 1000); }

void ComboDisplay::onEnable() {
    HitDisplay::onEnable();
    sync();
}

hits::Numbers ComboDisplay::sample() const {
    hits::Numbers n;
    n.combo = 5;
    n.comboBest = 12;
    return n;
}

void ComboDisplay::parts(std::vector<readout::Part>& out, const hits::Numbers* n) const {
    const int c = n ? n->combo : 0;
    out.push_back({n ? std::to_string(std::min(c, 999)) : "", "00", true,
                   shade(c >= 8 ? theme::accent(1.f) : c >= 4 ? theme::accent2(1.f) : 0)});
    if (best_) out.insert(out.end(), {{i18n::tr("best"), "", false, 0, true}, {n ? std::to_string(std::min(n->comboBest, 999)) : "", "00"}});
}

void ComboDisplay::ownSettings() {
    flag("Best this session", best_, "best");
    if (best_ && theme::buttonRow("Best so far", "Reset")) hits::forgetBest(hits::Combo);
    if (best_) theme::gap();
    unitRow({{"best", best_}});
    flag("Being hit ends the combo", endWhenHurt_, "endWhenHurt");
}

void ComboDisplay::rareSettings() {
    number("Show from", from_, "from", 0, 10, from_ ? "%d hits" : "Always");
    number("Pause that ends the combo", pause_, "pause", 1, 10, "%d s");
}

HitPingDisplay::HitPingDisplay()
    : HitDisplay("Hit Ping",
                 "How long a hit takes until the server says it landed: your ping plus the server's own delay, measured with "
                 "every hit.",
                 "Hit Ping", readout::HitPingSlot) {
    present("Hit Ping", "HUD", "hitping", "How long your hits take to land.");
}

void HitPingDisplay::readOwn() {
    average_ = setting("average", true);
    good_ = std::clamp(setting("good", 100), 30, 400);
}

hits::Numbers HitPingDisplay::sample() const {
    hits::Numbers n;
    n.ping = 64.f;
    n.pingAverage = 71.f;
    return n;
}

void HitPingDisplay::parts(std::vector<readout::Part>& out, const hits::Numbers* n) const {
    auto text = [](float v) { return v < 0.f ? std::string("-") : std::to_string(std::min(int(std::lround(v)), 999)); };
    auto tint = [&](float v) {
        return shade(v < 0.f ? 0 : v <= float(good_) ? theme::good(1.f) : v <= float(good_) * 2.f ? theme::amber(1.f) : theme::bad(1.f));
    };
    const float now = n ? n->ping : -1.f, mean = n ? n->pingAverage : -1.f;
    out.insert(out.end(), {{text(now), "000", true, tint(now)}, {"ms", "", false}});
    if (average_) out.insert(out.end(), {{"ø", "", false, 0, true}, {text(mean), "000", true, tint(mean)}});
}

void HitPingDisplay::ownSettings() { flag("Average of the last ten", average_, "average"); }

void HitPingDisplay::unitSettings() { unitRow({{"ms", true}}); }

void HitPingDisplay::valueSettings() { number("Green up to", good_, "good", 30, 400, "%d ms", "Yellow up to twice as much, red above.", &place_); }

static const i18n::Entry german[] = {
    {"How far away your last hit was.", "Wie weit dein letzter Treffer war."},
    {"Your landed hits in a row.", "Deine Treffer hintereinander."},
    {"How long your hits take to land.", "Wie lange deine Treffer brauchen."},
    {"Reach", "Reach"},
    {"Combo", "Combo"},
    {"Hit Ping", "Treffer-Ping"},
    {"By distance", "Nach Abstand"},
    {"By length", "Nach Länge"},
    {"Only during a fight", "Nur im Kampf"},
    {"Stays for", "Bleibt"},
    {"Light up on every hit", "Bei jedem Treffer aufleuchten"},
    {"Average of the last ten", "Schnitt der letzten zehn"},
    {"Longest this session", "Weitester dieser Sitzung"},
    {"Show from", "Zeigen ab"},
    {"%d hits", "%d Treffern"},
    {"From how far away you hit your target, as the game itself measured it. It only reads your hits and changes nothing "
     "about your reach.",
     "Aus welcher Entfernung du dein Ziel triffst, so wie das Spiel es selbst gemessen hat. Es liest nur deine "
     "Treffer und ändert nichts an deiner Reichweite."},
    {"The hits you land in a row. Only hits the server confirms count.",
     "Deine Treffer hintereinander. Es zählen nur Treffer, die der Server bestätigt."},
    {"How long a hit takes until the server says it landed: your ping plus the server's own delay, measured with every hit.",
     "Wie lange ein Treffer braucht, bis der Server ihn bestätigt: dein Ping plus die Wartezeit des Servers, gemessen bei "
     "jedem Treffer."},
    {"Hits on animals and mobs too", "Auch Treffer auf Tiere und Mobs"},
    {"Off, only hits on players count.", "Aus zählen nur Treffer auf Spieler."},
    {"Decimals", "Nachkommastellen"},
    {"%.1f blocks", "%.1f Blöcke"},
    {"Yellow down to 0.8 blocks less, red below.", "Gelb bis 0,8 Blöcke darunter, sonst rot."},
    {"Being hit ends the combo", "Ein Treffer gegen dich beendet die Combo"},
    {"Pause that ends the combo", "Pause, die die Combo beendet"},
};
static const i18n::Table table(german);
