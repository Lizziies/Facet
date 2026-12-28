#include "Ping.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "hook/Net.hpp"
#include "ui/Readout.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <vector>

namespace {

constexpr const char* colors[] = {"Normal", "Accent", "By ping", "Custom"};
std::atomic<bool> hooked{true};

std::string tenths(float v) { return v < 0.f ? "-" : std::format("{:.1f}", std::min(v, 99.9f)); }

}

PingDisplay::PingDisplay()
    : Module("Ping",
             "Your ping to the server, timed from Minecraft's own connection checks, so Facet sends nothing. If you like with "
             "jitter, packet loss and a graph.") {
    present("Ping", "HUD", "ping", "Response time, jitter, packet loss.");
    readout::enlist(readout::PingSlot, {this, &place_, &layout_, [this](const readout::Sheet& s) { return measure(s); },
                                        [this](ImDrawList* d, const readout::Sheet& s, ImVec2 at, ImVec2 size, float alpha, bool) {
                                            if (!client::inGame()) example();
                                            paint(d, s, at, size, alpha);
                                        }});
}

void PingDisplay::readSettings() {
    color_ = std::clamp(setting("color", 2), 0, int(std::size(colors)) - 1);
    own_.load(settings(), "colorCustom");
    good_ = std::clamp(setting("good", 60), 10, 300);
    label_ = setting("label", true);
    always_ = setting("always", false);
    jitter_ = setting("jitter", false);
    loss_ = setting("loss", false);
    graph_ = setting("graph", false);
    flash_ = setting("flash", true);
    flashMs_ = std::clamp(setting("flashMs", 600), 40, 1500);
    graphAt_ = std::clamp(setting("graphAt", -1), -1, int(std::size(readout::graphSpots)) - 1);
    readout::load(settings(), place_, layout_);
}

// grey only once the game's socket calls were tried and could not be reached
bool PingDisplay::available() const { return hooked; }

void PingDisplay::onEnable() {
    hooked = net::start();
    readAt_ = -10.0;
    lit_ = 0.f;
}

void PingDisplay::onDisable() {
    net::stop();
    readout::hide(readout::PingSlot);
}

ImU32 PingDisplay::colorOf(int ms) const {
    if (color_ == 1) return theme::accent2(1.f);
    if (color_ == 3) return theme::rgba(own_.rgb(), 1.f);
    if (color_ != 2 || ms < 0) return 0;
    return ms <= good_ ? theme::good(1.f) : ms <= good_ * 2 ? theme::amber(1.f) : theme::bad(1.f);
}

int PingDisplay::graphSpot(const readout::Sheet& s) const {
    const int picked = graphAt_;
    return picked >= 0 ? picked : s.boxed ? readout::Behind : readout::Under;
}

ImVec2 PingDisplay::measure(const readout::Sheet& s) const {
    auto& parts = readout::beginParts({{"", "0000"}, {"ms", "", false}});
    if (jitter_) parts.insert(parts.end(), {{"±", "", false, 0, true}, {"", "00.0"}, {"ms", "", false}});
    if (loss_) parts.insert(parts.end(), {{i18n::tr("loss"), "", false, 0, true}, {"", "00.0"}, {"%", "", false}});
    ImVec2 size = readout::rowSize(s, label_ ? layout_.name("Ping") : "", parts);
    if (graph_) size.x = std::max(size.x, std::round(float(ping::historySize) * 2.f * std::max(1.f, std::round(s.k))));
    if (graph_ && graphSpot(s) == readout::Under) size.y += readout::graphHeight(s);
    return size;
}

// the launcher talks to no server: a good connection with a small jump in it
void PingDisplay::example() {
    ms_ = 24;
    jitterMs_ = 1.8f;
    lossPct_ = 0.f;
    for (size_t i = 0; i < std::size(history_); i++) history_[i] = i % 31 == 20 ? 41.f : 24.f + 2.f * std::sin(float(i) * 1.3f);
}

void PingDisplay::paint(ImDrawList* d, const readout::Sheet& s, ImVec2 at, ImVec2 size, float alpha) const {
    const look::Box box = readout::plate(d, s, readout::PingSlot, at, size, alpha, flash_ ? lit_ : 0.f);
    if (graph_) curve(d, s, box, alpha);
    bool byPing = color_ == 2;
    auto& parts = readout::beginParts();
    parts.insert(parts.end(), {{ms_ >= 0 ? std::to_string(std::min(ms_, 9999)) : "-", "0000", true, colorOf(ms_)}, {"ms", "", false}});
    if (jitter_) {
        ImU32 c = !byPing || jitterMs_ < 0.f ? 0 : jitterMs_ <= 5.f ? theme::good(1.f) : jitterMs_ <= 15.f ? theme::amber(1.f) : theme::bad(1.f);
        if (color_ == 1) c = theme::accent2(1.f);
        if (color_ == 3) c = theme::rgba(own_.rgb(), 1.f);
        parts.insert(parts.end(), {{"±", "", false, 0, true}, {tenths(jitterMs_), "00.0", true, c}, {"ms", "", false}});
    }
    if (loss_) {
        ImU32 c = !byPing || lossPct_ < 0.f ? 0 : lossPct_ <= 0.5f ? theme::good(1.f) : lossPct_ <= 2.f ? theme::amber(1.f) : theme::bad(1.f);
        if (color_ == 1) c = theme::accent2(1.f);
        if (color_ == 3) c = theme::rgba(own_.rgb(), 1.f);
        parts.insert(parts.end(), {{i18n::tr("loss"), "", false, 0, true}, {tenths(lossPct_), "00.0", true, c}, {"%", "", false}});
    }
    readout::row(d, s, at, size, alpha, label_ ? layout_.name("Ping") : "", parts);
}

void PingDisplay::curve(ImDrawList* d, const readout::Sheet& s, const look::Box& box, float alpha) const {
    std::vector<float> known;
    for (float v : history_)
        if (v >= 0.f) known.push_back(v);
    if (known.empty()) return;
    std::nth_element(known.begin(), known.begin() + std::ptrdiff_t(known.size() / 2), known.end());
    const float median = known[known.size() / 2];
    const float top = std::max({20.f, median * 2.f, *std::max_element(known.begin(), known.end()) * 1.1f});
    auto& bars = readout::beginBars();
    for (float v : history_) {
        const bool spike = v > median * 1.5f && v - median > 15.f;
        const ImU32 ink = color_ == 2 ? colorOf(int(std::lround(v))) : color_ == 3 ? theme::rgba(own_.rgb(), 1.f) : theme::accent(1.f);
        bars.push_back({v < 0.f ? -1.f : std::min(1.f, v / top), spike ? theme::bad(1.f) : ink, spike});
    }
    readout::graph(d, s, box, alpha, graphSpot(s), bars);
}

// Without a server (a local world, the game's menus) there is nothing to show, so Ping asks for no frames then.
bool PingDisplay::draws() const {
#ifdef FACET_SHOTS
    return true;
#else
    return place_.visible() && (always_ || net::stats().online);
#endif
}

void PingDisplay::read() {
#ifdef FACET_SHOTS
    // screenshot builds have no server; a calm connection with one spike
    ms_ = 23;
    jitterMs_ = 1.4f;
    lossPct_ = 0.f;
    for (size_t i = 0; i < ping::historySize; i++) history_[i] = 22.f + 2.f * std::sin(float(i) * 0.7f) + (i == 31 ? 30.f : 0.f);
    return;
#endif
    ping::Stats s = net::stats();
    int before = ms_;
    ms_ = net::ping();
    jitterMs_ = s.jitter;
    lossPct_ = s.loss;
    net::history(history_);
    // a jump the player would feel lights the edge, like a click on CPS
    if (before >= 0 && ms_ >= 0 && ms_ - before >= std::max(20, before / 2)) lit_ = 1.f;
}

void PingDisplay::onFrame(ImDrawList* draw) {
    if (!place_.visible()) {
        readout::hide(readout::PingSlot);
        return;
    }
    if (lit_ > 0.f) lit_ = std::max(0.f, lit_ - ImGui::GetIO().DeltaTime * 1000.f / float(flashMs_));
    double now = ImGui::GetTime();
    if (now - readAt_ >= 0.25) {
        readAt_ = now;
        read();
    }
    if (ms_ < 0 && !always_) {
        readout::hide(readout::PingSlot);
        return;
    }
    readout::show(readout::PingSlot, draw);
}

void PingDisplay::drawText() {
    theme::heading("Text");
    if (layout_.alignRow(settings(), place_)) saved();
    ink("Number color", "color", colors, color_, own_);
    if (color_ == 2) number("Green up to", good_, "good", 10, 300, "%d ms", "Yellow up to twice as much, red above.", &place_);
    if (layout_.unitRow(settings(), {{"ms", true}})) saved();
    flag("Name", label_, "label");
    if (label_ && layout_.nameRows(settings(), place_.face(), "Ping")) saved();
}

void PingDisplay::drawSettings() {
    const ping::Stats s = net::stats();
    theme::heading("Show");
    flag("Jitter", jitter_, "jitter", "How much the ping changes from check to check. A steady ping feels better than a lower one that jumps.");
    flag("Packet loss", loss_, "loss", "How many of the server's packets never arrived in the last ten seconds.");
    flag("Ping graph", graph_, "graph", "The last two minutes. A jump is red, a gap is a check without an answer.");
    if (graph_) {
        int spot = graphAt_ >= 0 ? graphAt_.load() : int(place_.face().rows ? readout::Behind : readout::Under);
        theme::gap();
        if (theme::chips("graphAt", readout::graphSpots, spot)) {
            graphAt_ = spot;
            settings()["graphAt"] = spot;
            saved();
        }
        theme::gap();
    }
    flag("Flash on a jump", flash_, "flash", "When the ping jumps by 20 ms or by half of it.");
    flag("Also without a server", always_, "always");
    if (!s.online && !always_) theme::hint("Shows once you are on a server. A world on your own PC has no ping.");
    if (!s.online) return;
    theme::heading("Right now");
    theme::stat("Ping", s.rtt >= 0.f ? std::format("{:.1f} ms", s.rtt) : "-");
    theme::stat("Jitter", s.jitter >= 0.f ? std::format("{:.1f} ms", s.jitter) : "-");
    theme::stat("Packet loss", s.loss >= 0.f ? std::format("{:.1f} %", s.loss) : "-");
    theme::hint("Minecraft checks its connection about every two and a half seconds, and Facet times the answer.");
}

void PingDisplay::drawRare() {
    if (flash_) number("Flash duration", flashMs_, "flashMs", 40, 1500, "%d ms", nullptr, &place_);
    if (layout_.smallRow(settings())) saved();
}

static const i18n::Entry german[] = {
    {"Flash duration", "Leuchtdauer"},
    {"Response time, jitter, packet loss.", "Antwortzeit, Jitter, Paketverlust."},
    {"loss", "Verlust"},
    {"Show", "Anzeigen"},
    {"Jitter", "Jitter"},
    {"Packet loss", "Paketverlust"},
    {"Ping graph", "Ping-Kurve"},
    {"Also without a server", "Auch ohne Server"},
    {"Number color", "Zahlenfarbe"},
    {"Accent", "Akzentfarbe"},
    {"By ping", "Nach Ping"},
    {"Green up to", "Grün bis"},
    {"%d ms", "%d ms"},
    {"Flash on a jump", "Aufleuchten bei einem Sprung"},
    {"Your ping to the server, timed from Minecraft's own connection checks, so Facet sends nothing. If you like with jitter, "
     "packet loss and a graph.",
     "Dein Ping zum Server, gemessen an den Verbindungsprüfungen, die Minecraft selbst macht. Facet sendet dafür nichts. Auf "
     "Wunsch mit Jitter, Paketverlust und einer Kurve."},
    {"Shows once you are on a server. A world on your own PC has no ping.",
     "Erscheint, sobald du auf einem Server bist. Eine Welt auf deinem eigenen PC hat keinen Ping."},
    {"How much the ping changes from check to check. A steady ping feels better than a lower one that jumps.",
     "Wie stark der Ping von Prüfung zu Prüfung schwankt. Ein ruhiger Ping fühlt sich besser an als ein niedrigerer, der "
     "springt."},
    {"How many of the server's packets never arrived in the last ten seconds.",
     "Wie viele Pakete vom Server in den letzten zehn Sekunden nie ankamen."},
    {"The last two minutes. A jump is red, a gap is a check without an answer.",
     "Die letzten zwei Minuten. Ein Sprung ist rot, eine Lücke ist eine Prüfung ohne Antwort."},
    {"When the ping jumps by 20 ms or by half of it.", "Wenn der Ping um 20 ms oder um die Hälfte springt."},
    {"Right now", "Gerade jetzt"},
    {"Minecraft checks its connection about every two and a half seconds, and Facet times the answer.",
     "Minecraft prüft seine Verbindung etwa alle zweieinhalb Sekunden, und Facet stoppt die Zeit bis zur Antwort."},
    {"Yellow up to twice as much, red above.", "Gelb bis zum Doppelten, darüber rot."},
};
static const i18n::Table table(german);
