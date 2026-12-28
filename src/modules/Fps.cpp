#include "Fps.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "core/PerThread.hpp"
#include "hook/Frames.hpp"
#include "ui/Readout.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>
#include <vector>

namespace {

constexpr const char* colors[] = {"Normal", "Accent", "By speed", "Custom"};
constexpr const char* paces[] = {"Fast", "Normal", "Calm"};
constexpr double paceMs[] = {250.0, 500.0, 1000.0};
// a frame this long is a loading screen, not play
constexpr double restartMs = 2000.0;

}

FpsDisplay::FpsDisplay()
    : Module("FPS",
             "Your frames per second, and if you like the frame time, 1 % lows and a graph in which every stutter sticks out.") {
    present("FPS", "HUD", "fps", "Frames per second and stutters.");
    readout::enlist(readout::FpsSlot, {this, &place_, &layout_, [this](const readout::Sheet& s) { return measure(s); },
                                       [this](ImDrawList* d, const readout::Sheet& s, ImVec2 at, ImVec2 size, float alpha, bool) {
                                           if (!client::inGame()) example();
                                           paint(d, s, at, size, alpha);
                                       }});
}

void FpsDisplay::readSettings() {
    color_ = std::clamp(setting("color", 0), 0, int(std::size(colors)) - 1);
    own_.load(settings(), "colorCustom");
    target_ = std::clamp(setting("target", 144), 30, 480);
    pace_ = std::clamp(setting("pace", 1), 0, int(std::size(paces)) - 1);
    label_ = setting("label", true);
    count_ = setting("count", true);
    frameTime_ = setting("frameTime", false);
    lows_ = setting("lows", false);
    graph_ = setting("graph", false);
    windowSeconds_ = std::clamp(setting("lowSeconds", 3), 1, 5);
    spikePercent_ = std::clamp(setting("spikePercent", 200), 125, 400);
    graphAt_ = std::clamp(setting("graphAt", -1), -1, int(std::size(readout::graphSpots)) - 1);
    if (!frameTime_ && !lows_) count_ = true;
    readout::load(settings(), place_, layout_);
}

void FpsDisplay::applied() {
    if (count_ || frameTime_ || lows_) return;
    count_ = true;
    settings()["count"] = true;
}

void FpsDisplay::onEnable() {
    fps_ = low_ = 0;
    ms_ = 0.f;
    last_ = {};
    next_ = filled_ = 0;
    sinceUpdate_ = 0.0;
    framesSince_ = 0;
}

// the shown numbers change a few times a second, so they can be read; the graph follows every frame
void FpsDisplay::update() {
    if (!framesSince_ || sinceUpdate_ <= 0.) return;
    fps_ = std::min(9999, int(std::lround(double(framesSince_) * 1000.0 / sinceUpdate_)));
    ms_ = float(sinceUpdate_ / double(framesSince_));
    sinceUpdate_ = 0.0;
    framesSince_ = 0;
    if (!lows_) return;
    auto& recent = perThread<std::vector<float>, struct RecentFrames>();
    const double lowWindowMs = 1000. * windowSeconds_.load();
    recent.clear();
    recent.reserve(frames_.size());
    double total = 0.0;
    for (size_t i = 0; i < filled_ && total < lowWindowMs; i++) {
        float f = frames_[(next_ + frames_.size() - 1 - i) % frames_.size()];
        recent.push_back(f);
        total += f;
    }
    if (recent.empty()) return;
    // the frame time that 1 % of the frames took longer than
    size_t rank = recent.size() - 1 - recent.size() / 100;
    std::nth_element(recent.begin(), recent.begin() + std::ptrdiff_t(rank), recent.end());
    low_ = std::min(9999, int(std::lround(1000.0 / std::max(0.1f, recent[rank]))));
}

int FpsDisplay::graphSpot(const readout::Sheet& s) const {
    const int picked = graphAt_;
    return picked >= 0 ? picked : s.boxed ? readout::Behind : readout::Under;
}

ImVec2 FpsDisplay::measure(const readout::Sheet& s) const {
    auto& parts = readout::beginParts();
    if (count_) parts.push_back({"", "0000"});
    if (frameTime_) parts.insert(parts.end(), {{"", "00.0", true, 0, true}, {"ms", "", false}});
    if (lows_) parts.insert(parts.end(), {{"1%", "", false, 0, true}, {"", "0000"}});
    ImVec2 size = readout::rowSize(s, label_ ? layout_.name("FPS") : "", parts);
    if (graph_ && graphSpot(s) == readout::Under) size.y += readout::graphHeight(s);
    return size;
}

// the launcher has no game to measure: a smooth run with one stutter in it
void FpsDisplay::example() {
    if (fps_ == 240 && low_ == 187 && filled_ == frames_.size()) return;
    fps_ = 240;
    low_ = 187;
    ms_ = 4.2f;
    next_ = 0;
    filled_ = frames_.size();
    for (size_t i = 0; i < frames_.size(); i++) frames_[i] = i % 97 == 60 ? 12.f : 4.2f + 0.45f * std::sin(float(i) * 0.9f) * std::cos(float(i) * 0.23f);
}

void FpsDisplay::curve(ImDrawList* d, const readout::Sheet& s, const look::Box& box, float alpha) const {
    const float top = std::max(4.f, ms_ * 2.5f), spike = ms_ * float(spikePercent_) * 0.01f, col = std::max(1.f, std::round(s.k));
    const size_t room = std::min(frames_.size(), size_t(std::max(1.f, (box.b.x - box.a.x) / col))), shown = std::min(filled_, room);
    auto& bars = readout::beginBars();
    bars.assign(room, {-1.f});
    for (size_t i = 0; i < shown; i++) {
        const float f = frames_[(next_ + frames_.size() - 1 - i) % frames_.size()];
        const bool stutter = f > spike && ms_ > 0.f;
        bars[room - 1 - i] = {std::min(1.f, f / top), stutter ? theme::bad(1.f) : theme::accent(1.f), stutter};
    }
    readout::graph(d, s, box, alpha, graphSpot(s), bars);
}

void FpsDisplay::paint(ImDrawList* d, const readout::Sheet& s, ImVec2 at, ImVec2 size, float alpha) {
    const look::Box box = readout::plate(d, s, readout::FpsSlot, at, size, alpha);
    if (graph_ && filled_) curve(d, s, box, alpha);
    ImU32 color = 0;
    if (color_ == 1) color = theme::accent2(1.f);
    if (color_ == 3) color = theme::rgba(own_.rgb(), 1.f);
    if (color_ == 2) {
        const int good = target_;
        color = fps_ >= good ? theme::good(1.f) : fps_ * 10 >= good * 6 ? theme::amber(1.f) : theme::bad(1.f);
    }
    auto& parts = readout::beginParts();
    if (count_) parts.push_back({std::to_string(fps_), "0000", true, color});
    if (frameTime_) parts.insert(parts.end(), {{std::format("{:.1f}", std::min(ms_, 99.9f)), "00.0", true, 0, true}, {"ms", "", false}});
    if (lows_) parts.insert(parts.end(), {{"1%", "", false, 0, true}, {std::to_string(low_), "0000"}});
    readout::row(d, s, at, size, alpha, label_ ? layout_.name("FPS") : "", parts);
}

void FpsDisplay::onFrame(ImDrawList* draw) {
    if (!place_.visible()) {
        readout::hide(readout::FpsSlot);
        return;
    }
    static const double perMs = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return double(f.QuadPart) / 1000.0;
    }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    // hidden behind one of the game's screens it is not drawn, and the time since then is not one frame
    const unsigned present = frames::count();
    if (last_.QuadPart && present - std::exchange(present_, present) <= 1) {
        double ms = double(now.QuadPart - last_.QuadPart) / perMs;
        if (ms > 0.0 && ms < restartMs) {
            frames_[next_] = float(ms);
            next_ = (next_ + 1) % frames_.size();
            filled_ = std::min(filled_ + 1, frames_.size());
            sinceUpdate_ += ms;
            framesSince_++;
            if (sinceUpdate_ >= paceMs[pace_]) update();
        } else if (ms >= restartMs) {
            // Paused for an editor or a world change. Do not mix the two samples.
            next_ = filled_ = 0;
            sinceUpdate_ = 0.;
            framesSince_ = fps_ = low_ = 0;
            ms_ = 0.f;
        }
    }
    last_ = now;
    readout::show(readout::FpsSlot, draw);
}

void FpsDisplay::onDisable() { readout::hide(readout::FpsSlot); }

void FpsDisplay::drawText() {
    theme::heading("Text");
    if (layout_.alignRow(settings(), place_)) saved();
    ink("Number color", "color", colors, color_, own_);
    if (color_ == 2) number("Green from", target_, "target", 30, 480, "%d FPS", "Yellow down to 60 % of it, red below. Your monitor's refresh rate is a good pick.", &place_);
    flag("Name", label_, "label");
    if (label_ && layout_.nameRows(settings(), place_.face(), "FPS")) saved();
}

void FpsDisplay::drawSettings() {
    theme::heading("Show");
    flag("Frames per second", count_, "count", nullptr, frameTime_ || lows_);
    flag("Frame time", frameTime_, "frameTime");
    flag("1 % lows", lows_, "lows", "The rate your slowest frames still reach. Far below the FPS means stutter.");
    if (layout_.unitRow(settings(), {{"ms", frameTime_}, {"1%", lows_}})) saved();
    flag("Frame graph", graph_, "graph", "One column per frame, stutters in red.");
    if (!graph_) return;
    int spot = graphAt_ >= 0 ? graphAt_.load() : int(place_.face().rows ? readout::Behind : readout::Under);
    theme::gap();
    if (theme::chips("graphAt", readout::graphSpots, spot)) {
        graphAt_ = spot;
        settings()["graphAt"] = spot;
        saved();
    }
    theme::gap();
}

void FpsDisplay::drawRare() {
    pick("Updates", "pace", paces, pace_);
    if (lows_) number("1 % lows measured over", windowSeconds_, "lowSeconds", 1, 5, "%d s", nullptr, &place_);
    if (graph_) number("Red bars above", spikePercent_, "spikePercent", 125, 400, "%d %%", "200 % is a frame that took twice as long as the average.", &place_);
    if ((label_ || frameTime_ || lows_) && layout_.smallRow(settings())) saved();
}

static const i18n::Entry german[] = {
    {"Red bars above", "Rote Balken ab"},
    {"Frames per second and stutters.", "Bilder pro Sekunde und Ruckler."},
    {"Show", "Anzeigen"},
    {"Frame time", "Frametime"},
    {"1 % lows", "1 % Lows"},
    {"Frame graph", "Frame-Kurve"},
    {"Number color", "Zahlenfarbe"},
    {"Accent", "Akzentfarbe"},
    {"By speed", "Nach Tempo"},
    {"Green from", "Grün ab"},
    {"%d FPS", "%d FPS"},
    {"Updates", "Aktualisierung"},
    {"Fast", "Schnell"},
    {"Normal", "Normal"},
    {"Calm", "Ruhig"},
    {"Your frames per second, and if you like the frame time, 1 % lows and a graph in which every stutter sticks out.",
     "Deine Bilder pro Sekunde, auf Wunsch mit Frametime, 1 % Lows und einer Kurve, in der jeder Ruckler auffällt."},
    {"Frames per second", "Bilder pro Sekunde"},
    {"1 % lows measured over", "1-%-Lows gemessen über"},
    {"The rate your slowest frames still reach. Far below the FPS means stutter.",
     "So viele FPS schaffen auch deine langsamsten Bilder. Weit unter den FPS heißt: Es ruckelt."},
    {"One column per frame, stutters in red.", "Eine Säule pro Bild, Ruckler in Rot."},
    {"200 % is a frame that took twice as long as the average.", "200 % ist ein Bild, das doppelt so lang wie der Schnitt gebraucht hat."},
    {"Yellow down to 60 % of it, red below. Your monitor's refresh rate is a good pick.",
     "Gelb bis 60 % davon, darunter rot. Die Bildrate deines Monitors ist eine gute Wahl."},
};
static const i18n::Table table(german);
