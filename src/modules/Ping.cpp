#include "Ping.hpp"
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

constexpr const char* colors[] = {"White", "Accent", "By ping", "Custom"};
constexpr const char* sources[] = {"Live", "Like the server"};
constexpr const char* paces[] = {"Fast", "Normal", "Calm"};
constexpr double paceSeconds[] = {0.25, 0.5, 1.0};
std::atomic<bool> hooked{true};

std::string tenths(float v) { return v < 0.f ? "-" : std::format("{:.1f}", std::min(v, 99.9f)); }

}

PingDisplay::PingDisplay()
    : Module("Ping",
             "Shows your ping to the server: how long a message takes there and back, and if you like how much it "
             "wobbles, how many packets get lost and a graph of the last seconds. Facet reads it from the game's own "
             "traffic with the server, so it sends nothing and holds nothing back. A world on your own PC has no ping.") {
    present("Ping", "HUD", "ping", "Your round trip to the server, jitter and packet loss.");
    hud::add({this, &place_, [this](float k) { return measure(k); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, alpha, measure(k)); }});
}

void PingDisplay::readSettings() {
    style_ = std::clamp(setting("style", 0), 0, int(std::size(readout::styles)) - 1);
    color_ = std::clamp(setting("color", 2), 0, int(std::size(colors)) - 1);
    own_.load(settings(), "colorCustom");
    good_ = std::clamp(setting("good", 60), 10, 300);
    source_ = std::clamp(setting("source", 0), 0, int(std::size(sources)) - 1);
    pace_ = std::clamp(setting("pace", 1), 0, int(std::size(paces)) - 1);
    label_ = setting("label", true);
    always_ = setting("always", false);
    jitter_ = setting("jitter", false);
    loss_ = setting("loss", false);
    graph_ = setting("graph", false);
    flash_ = setting("flash", true);
    flashMs_ = std::clamp(setting("flashMs", 600), 40, 1500);
    net::preferServer(source_ == 1);
    place_.load(settings());
    layout_.load(settings());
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
    readout::took(readout::PingSlot, 0.f);
}

ImU32 PingDisplay::colorOf(int ms) const {
    if (color_ == 1) return theme::accent2(1.f);
    if (color_ == 3) return theme::rgba(own_.rgb(), 1.f);
    if (color_ != 2 || ms < 0) return 0;
    return ms <= good_ ? theme::good(1.f) : ms <= good_ * 2 ? theme::amber(1.f) : theme::bad(1.f);
}

ImVec2 PingDisplay::measure(float k) const {
    auto& parts = readout::beginParts({{"", "0000"}, {"ms", "", false}});
    if (jitter_) parts.insert(parts.end(), {{"±", "", false, 0, true}, {"", "00.0"}, {"ms", "", false}});
    if (loss_) parts.insert(parts.end(), {{i18n::tr("loss"), "", false, 0, true}, {"", "00.0"}, {"%", "", false}});
    ImVec2 size = readout::rowSize(k, layout_, label_ ? "Ping" : "", parts, place_.numberMul(), place_.textMul());
    if (graph_) {
        // two pixels a column at least, so six seconds of round trips fit
        readout::Metrics m = readout::metrics(k, place_.numberMul(), place_.textMul());
        size.x = std::max(size.x, std::round(float(ping::historySize) * 2.f * std::max(1.f, std::round(k)) + m.padX * 2.f + m.edge));
        size.y += std::round(20.f * k);
    }
    return size;
}

ImVec2 PingDisplay::spot(ImVec2) const { return readout::corner(readout::PingSlot); }

void PingDisplay::paint(ImDrawList* d, ImVec2 at, float k, float alpha, ImVec2 size) {
    auto style = readout::Style(style_.load());
    bool right = readout::onRight(at, size);
    readout::back(d, at, {at.x + size.x, at.y + size.y}, k, alpha, style, right, flash_ ? lit_ : 0.f, place_.numberMul(),
                  place_.textMul());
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
    readout::row(d, at, size.x, k, alpha, style, right, layout_, label_ ? "Ping" : "", parts, place_.numberMul(),
                 place_.textMul());
    if (graph_) graph(d, at, size, k, alpha, right);
}

// one column per eighth of a second, the shortest round trip in it; a gap where the server said nothing
void PingDisplay::graph(ImDrawList* d, ImVec2 at, ImVec2 size, float k, float alpha, bool right) {
    readout::Metrics m = readout::metrics(k, place_.numberMul(), place_.textMul());
    float h = std::round(20.f * k) - m.gap, line = std::max(1.f, std::round(k));
    float x0 = at.x + m.padX + (right ? 0.f : m.edge), x1 = at.x + size.x - m.padX - (right ? m.edge : 0.f);
    float bottom = at.y + size.y - m.gap;
    d->AddRectFilled({x0, bottom - 1.f}, {x1, bottom}, theme::line(alpha));
    std::vector<float> known;
    for (float v : history_)
        if (v >= 0.f) known.push_back(v);
    if (known.empty()) return;
    std::nth_element(known.begin(), known.begin() + std::ptrdiff_t(known.size() / 2), known.end());
    float median = known[known.size() / 2];
    float top = std::max({20.f, median * 2.f, *std::max_element(known.begin(), known.end()) * 1.1f});
    float col = (x1 - x0) / float(ping::historySize);
    for (size_t i = 0; i < ping::historySize; i++) {
        float v = history_[i];
        if (v < 0.f) continue;
        float a = std::round(x0 + float(i) * col), b = std::max(a + line, std::round(x0 + float(i + 1) * col));
        float bar = std::max(line, std::round(std::min(1.f, v / top) * h));
        bool spike = v > median * 1.5f && v - median > 15.f;
        ImU32 ink = color_ == 2 ? colorOf(int(std::lround(v))) : color_ == 3 ? theme::rgba(own_.rgb(), alpha) : theme::accent(alpha);
        if (color_ == 2) ink = (ink & ~IM_COL32_A_MASK) | (ImU32(255.f * alpha) << IM_COL32_A_SHIFT);
        if (spike) {
            d->AddRectFilled({a, bottom - bar}, {b, bottom}, theme::bad(alpha));
            continue;
        }
        d->AddRectFilled({a, bottom - bar}, {b, bottom}, (ink & ~IM_COL32_A_MASK) | (ImU32(76.f * alpha) << IM_COL32_A_SHIFT));
        d->AddRectFilled({a, bottom - bar}, {b, bottom - bar + line}, ink);
    }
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
        readout::took(readout::PingSlot, 0.f);
        return;
    }
    if (lit_ > 0.f) lit_ = std::max(0.f, lit_ - ImGui::GetIO().DeltaTime * 1000.f / float(flashMs_));
    double now = ImGui::GetTime();
    if (now - readAt_ >= paceSeconds[pace_]) {
        readAt_ = now;
        read();
    }
    if (ms_ < 0 && !always_) {
        readout::took(readout::PingSlot, 0.f);
        return;
    }
    float k = place_.scale();
    ImVec2 size = measure(k);
    int from = draw->VtxBuffer.Size;
    paint(draw, place_.at(size, spot(size)), k, 1.f, size);
    hud::dim(draw, from, place_.opacity);
    readout::took(readout::PingSlot, place_.moved() ? 0.f : size.y);
}

void PingDisplay::drawSettings() {
    auto toggle = [&](const char* label, std::atomic<bool>& v, const char* key) {
        bool on = v;
        if (!theme::toggleRow(label, on)) return;
        v = !on;
        settings()[key] = !on;
        saved();
    };
    auto pick = [&](const char* id, std::span<const char* const> labels, std::atomic<int>& v, const char* key) {
        int picked = v;
        if (!theme::chips(id, labels, picked)) return false;
        v = picked;
        settings()[key] = picked;
        saved();
        return true;
    };
    if (!net::stats().online && !always_) {
        theme::hint("Singleplayer: hidden because there is no server ping. Turn on \"Also without a server\" or join a "
                    "server to see it in the game.");
    }
    hud::settings(place_);
    theme::heading("Show");
    toggle("Ping label", label_, "label");
    toggle("Jitter", jitter_, "jitter");
    theme::hint("How much the round trip wobbles from one moment to the next. A steady ping with low jitter feels "
                "better than a lower one that jumps.");
    toggle("Packet loss", loss_, "loss");
    theme::hint("The share of packets the game or the server had to ask for again over the last ten seconds, read from "
                "the connection's own repeat requests.");
    toggle("Ping graph", graph_, "graph");
    theme::hint("The last six seconds, one column per eighth of a second. A jump sticks out in red.");
    toggle("Also without a server", always_, "always");
    theme::hint("Off, the display goes away in a world on your own PC and in the menus, where there is no ping.");

    theme::heading("Measure");
    if (pick("source", sources, source_, "source")) net::preferServer(source_ == 1);
    theme::hint(source_ == 0
                    ? "The shortest round trip of the last half second, from the server's acknowledgements: about twenty "
                      "a second, so the number follows your connection at once and leaves out the moment the server "
                      "waits before it answers."
                    : "The game's own connected ping, about every five seconds: the same round trip the server and "
                      "other clients show, including the moment the server waits before it answers.");
    ping::Stats s = net::stats();
    if (s.online) {
        theme::stat("Live", s.live >= 0.f ? std::format("{:.0f} ms", s.live) : "-");
        theme::stat("Like the server", s.server >= 0.f ? std::format("{:.0f} ms", s.server) : "-");
        theme::stat("Jitter", s.jitter >= 0.f ? std::format("{:.1f} ms", s.jitter) : "-");
        theme::stat("Packet loss", s.loss >= 0.f ? std::format("{:.1f} %", s.loss) : "-");
    }

    theme::heading("Look");
    pick("style", readout::styles, style_, "style");
    int picked = color_;
    if (theme::ownChips("color", colors, picked, own_)) {
        color_ = picked;
        settings()["color"] = picked;
        if (picked == int(std::size(colors)) - 1) own_.store(settings(), "colorCustom");
        saved();
    }
    if (color_ == 2) {
        int good = good_;
        if (hud::slider(place_, "Green up to", &good, 10, 300, i18n::tr("%d ms"))) {
            good_ = good;
            settings()["good"] = good;
            saved();
        }
        theme::hint("Green up to this ping, amber up to twice as much, red above. Jitter is green up to 5 ms and red "
                    "from 15, packet loss green up to 0.5 % and red from 2 %.");
    }
    toggle("Flash on a jump", flash_, "flash");
    int fade = flashMs_;
    if (flash_ && hud::slider(place_, "Flash duration", &fade, 40, 1500, "%d ms")) {
        flashMs_ = fade;
        settings()["flashMs"] = fade;
        saved();
    }
    theme::hint("The edge lights up when the ping jumps by 20 ms or half of it at once.");

    theme::heading("Layout");
    if (layout_.settings(settings(), label_, true)) saved();
    theme::heading("Updates");
    pick("pace", paces, pace_, "pace");
    theme::hint("How often the numbers change: four, two or one time a second. The graph always keeps every eighth of a "
                "second.");
}

static const i18n::Entry german[] = {
    {"Flash duration", "Leuchtdauer"},
    {"Layout", "Anordnung"},
    {"Your round trip to the server, jitter and packet loss.", "Deine Antwortzeit zum Server, Jitter und Paketverlust."},
    {"Shows your ping to the server: how long a message takes there and back, and if you like how much it "
     "wobbles, how many packets get lost and a graph of the last seconds. Facet reads it from the game's own "
     "traffic with the server, so it sends nothing and holds nothing back. A world on your own PC has no ping.",
     "Zeigt deinen Ping zum Server: wie lange eine Nachricht hin und zurück braucht, und auf Wunsch, wie stark er "
     "schwankt, wie viele Pakete verloren gehen und eine Kurve der letzten Sekunden. Facet liest ihn aus dem Verkehr, "
     "den das Spiel sowieso mit dem Server hat, schickt also nichts und hält nichts zurück. Eine Welt auf deinem "
     "eigenen PC hat keinen Ping."},
    {"loss", "Verlust"},
    {"Show", "Anzeigen"},
    {"Ping label", "Ping-Beschriftung"},
    {"Jitter", "Jitter"},
    {"How much the round trip wobbles from one moment to the next. A steady ping with low jitter feels "
     "better than a lower one that jumps.",
     "Wie stark die Antwortzeit von einem Moment zum nächsten schwankt. Ein ruhiger Ping mit wenig Jitter fühlt sich "
     "besser an als ein niedrigerer, der springt."},
    {"Packet loss", "Paketverlust"},
    {"The share of packets the game or the server had to ask for again over the last ten seconds, read from "
     "the connection's own repeat requests.",
     "Der Anteil der Pakete, die das Spiel oder der Server in den letzten zehn Sekunden neu anfordern musste, gelesen "
     "aus den eigenen Nachfragen der Verbindung."},
    {"Ping graph", "Ping-Kurve"},
    {"The last six seconds, one column per eighth of a second. A jump sticks out in red.",
     "Die letzten sechs Sekunden, eine Säule pro Achtelsekunde. Ein Sprung sticht rot heraus."},
    {"Also without a server", "Auch ohne Server"},
    {"Singleplayer: hidden because there is no server ping. Turn on \"Also without a server\" or join a "
     "server to see it in the game.",
     "Im Einzelspieler ausgeblendet (kein Server-Ping) – schalte „Auch ohne Server“ ein oder tritt einem Server bei."},
    {"Off, the display goes away in a world on your own PC and in the menus, where there is no ping.",
     "Aus, verschwindet die Anzeige in einer Welt auf deinem eigenen PC und in den Menüs, wo es keinen Ping gibt."},
    {"Measure", "Messung"},
    {"Live", "Live"},
    {"Like the server", "Wie der Server"},
    {"The shortest round trip of the last half second, from the server's acknowledgements: about twenty "
     "a second, so the number follows your connection at once and leaves out the moment the server "
     "waits before it answers.",
     "Die kürzeste Antwortzeit der letzten halben Sekunde, aus den Empfangsbestätigungen des Servers: etwa zwanzig pro "
     "Sekunde, die Zahl folgt deiner Verbindung also sofort und lässt den Moment weg, den der Server mit der Antwort "
     "wartet."},
    {"The game's own connected ping, about every five seconds: the same round trip the server and "
     "other clients show, including the moment the server waits before it answers.",
     "Der eigene Verbindungs-Ping des Spiels, etwa alle fünf Sekunden: dieselbe Antwortzeit, die der Server und andere "
     "Clients zeigen, mit dem Moment, den der Server mit der Antwort wartet."},
    {"Look", "Aussehen"},
    {"Bar", "Balken"},
    {"Text only", "Nur Text"},
    {"White", "Weiß"},
    {"Accent", "Akzent"},
    {"By ping", "Nach Ping"},
    {"Green up to", "Grün bis"},
    {"%d ms", "%d ms"},
    {"Green up to this ping, amber up to twice as much, red above. Jitter is green up to 5 ms and red "
     "from 15, packet loss green up to 0.5 % and red from 2 %.",
     "Grün bis zu diesem Ping, gelb bis zum Doppelten, darüber rot. Jitter ist bis 5 ms grün und ab 15 rot, "
     "Paketverlust bis 0,5 % grün und ab 2 % rot."},
    {"Flash on a jump", "Aufleuchten bei einem Sprung"},
    {"The edge lights up when the ping jumps by 20 ms or half of it at once.",
     "Die Kante leuchtet auf, wenn der Ping auf einmal um 20 ms oder die Hälfte springt."},
    {"Updates", "Aktualisierung"},
    {"Fast", "Schnell"},
    {"Normal", "Normal"},
    {"Calm", "Ruhig"},
    {"How often the numbers change: four, two or one time a second. The graph always keeps every eighth of a "
     "second.",
     "Wie oft sich die Zahlen ändern: vier-, zwei- oder einmal pro Sekunde. Die Kurve behält immer jede Achtelsekunde."},
};
static const i18n::Table table(german);
