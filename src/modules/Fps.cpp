#include "Fps.hpp"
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

constexpr const char* colors[] = {"White", "Accent", "By speed", "Custom"};
constexpr const char* paces[] = {"Fast", "Normal", "Calm"};
constexpr double paceMs[] = {250.0, 500.0, 1000.0};
// a frame this long is a loading screen, not play
constexpr double restartMs = 2000.0;

}

FpsDisplay::FpsDisplay()
    : Module("FPS",
             "Shows your frames per second, and if you like the time a frame takes, your 1 % lows and a graph of the "
             "last frames, where every stutter sticks out. It reads the frames the game presents anyway, so measuring "
             "costs nothing.") {
    present("FPS", "HUD", "fps", "Frames per second, frame time and stutters.");
    hud::add({this, &place_, [this](float k) { return measure(k); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, alpha, measure(k)); }});
}

void FpsDisplay::readSettings() {
    style_ = std::clamp(setting("style", 0), 0, int(std::size(readout::styles)) - 1);
    color_ = std::clamp(setting("color", 0), 0, int(std::size(colors)) - 1);
    own_.load(settings(), "colorCustom");
    target_ = std::clamp(setting("target", 144), 30, 480);
    pace_ = std::clamp(setting("pace", 1), 0, int(std::size(paces)) - 1);
    label_ = setting("label", true);
    frameTime_ = setting("frameTime", false);
    lows_ = setting("lows", false);
    graph_ = setting("graph", false);
    windowSeconds_ = std::clamp(setting("lowSeconds", 3), 1, 5);
    spikePercent_ = std::clamp(setting("spikePercent", 200), 125, 400);
    place_.load(settings());
    layout_.load(settings());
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

ImVec2 FpsDisplay::measure(float k) const {
    auto& parts = readout::beginParts({{"", "0000"}});
    if (frameTime_) parts.insert(parts.end(), {{"", "00.0", true, 0, true}, {"ms", "", false}});
    if (lows_) parts.insert(parts.end(), {{"1%", "", false, 0, true}, {"", "0000"}});
    ImVec2 size = readout::rowSize(k, layout_, label_ ? "FPS" : "", parts, place_.numberMul(), place_.textMul());
    if (graph_) size.y += std::round(20.f * k);
    return size;
}

ImVec2 FpsDisplay::spot(ImVec2) const { return readout::corner(readout::FpsSlot); }

void FpsDisplay::paint(ImDrawList* d, ImVec2 at, float k, float alpha, ImVec2 size) {
    auto style = readout::Style(style_.load());
    bool right = readout::onRight(at, size);
    readout::back(d, at, {at.x + size.x, at.y + size.y}, k, alpha, style, right, 0.f, place_.numberMul(), place_.textMul());

    ImU32 color = 0;
    if (color_ == 1) color = theme::accent2(1.f);
    if (color_ == 3) color = theme::rgba(own_.rgb(), 1.f);
    if (color_ == 2) {
        int good = target_;
        color = fps_ >= good ? theme::good(1.f) : fps_ * 10 >= good * 6 ? theme::amber(1.f) : theme::bad(1.f);
    }
    auto& parts = readout::beginParts({{std::to_string(fps_), "0000", true, color}});
    if (frameTime_) parts.insert(parts.end(), {{std::format("{:.1f}", std::min(ms_, 99.9f)), "00.0", true, 0, true}, {"ms", "", false}});
    if (lows_) parts.insert(parts.end(), {{"1%", "", false, 0, true}, {std::to_string(low_), "0000"}});
    readout::row(d, at, size.x, k, alpha, style, right, layout_, label_ ? "FPS" : "", parts, place_.numberMul(),
                 place_.textMul());
    if (!graph_ || !filled_) return;

    readout::Metrics m = readout::metrics(k, place_.numberMul(), place_.textMul());
    float h = std::round(20.f * k) - m.gap, col = std::max(1.f, std::round(k));
    float x0 = at.x + m.padX + (right ? 0.f : m.edge), x1 = at.x + size.x - m.padX - (right ? m.edge : 0.f);
    float bottom = at.y + size.y - m.gap;
    // Compare each sample with the selected multiple of the moving mean.
    float top = std::max(4.f, ms_ * 2.5f), spike = ms_ * float(spikePercent_) * 0.01f;
    d->AddRectFilled({x0, bottom - 1.f}, {x1, bottom}, theme::line(alpha));
    size_t shown = std::min(filled_, size_t((x1 - x0) / col));
    for (size_t i = 0; i < shown; i++) {
        float f = frames_[(next_ + frames_.size() - 1 - i) % frames_.size()];
        float bar = std::max(1.f, std::round(std::min(1.f, f / top) * h));
        float x = x1 - float(i + 1) * col;
        bool stutter = f > spike && ms_ > 0.f;
        // a crisp line along the tops over a soft fill, and a stutter as one solid red bar
        d->AddRectFilled({x, bottom - bar}, {x + col, bottom}, stutter ? theme::bad(alpha) : theme::accent(0.3f * alpha));
        if (!stutter) d->AddRectFilled({x, bottom - bar}, {x + col, bottom - bar + col}, theme::accent(alpha));
    }
}

void FpsDisplay::onFrame(ImDrawList* draw) {
    if (!place_.visible()) {
        readout::took(readout::FpsSlot, 0.f);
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
    float k = place_.scale();
    ImVec2 size = measure(k);
    int from = draw->VtxBuffer.Size;
    paint(draw, place_.at(size, spot(size)), k, 1.f, size);
    hud::dim(draw, from, place_.opacity);
    readout::took(readout::FpsSlot, place_.moved() ? 0.f : size.y);
}

void FpsDisplay::onDisable() { readout::took(readout::FpsSlot, 0.f); }

void FpsDisplay::drawSettings() {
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
    theme::heading("Show");
    toggle("FPS label", label_, "label");
    toggle("Frame time", frameTime_, "frameTime");
    toggle("1 % lows", lows_, "lows");
    int seconds = windowSeconds_;
    if (lows_ && hud::slider(place_, "1% low window", &seconds, 1, 5, "%d s")) {
        windowSeconds_ = seconds;
        settings()["lowSeconds"] = seconds;
        saved();
    }
    if (lows_) theme::hint("Uses up to 2048 recent frames. A large gap below the FPS indicates uneven frame times.");
    toggle("Frame graph", graph_, "graph");
    int spike = spikePercent_;
    if (graph_ && hud::slider(place_, "Red bars above", &spike, 125, 400, "%d %%")) {
        spikePercent_ = spike;
        settings()["spikePercent"] = spike;
        saved();
    }
    if (graph_) theme::hint("200% means a frame took twice as long as average.");
    theme::heading("Look");
    pick("style", readout::styles, style_, "style");
    int picked = color_;
    if (theme::ownChips("color", colors, picked, own_)) {
        color_ = picked;
        settings()["color"] = picked;
        if (picked == int(std::size(colors)) - 1) own_.store(settings(), "colorCustom");
        saved();
    }
    int target = target_;
    if (color_ == 2) {
        if (hud::slider(place_, "Green from", &target, 30, 480, i18n::tr("%d FPS"))) {
            target_ = target;
            settings()["target"] = target;
            saved();
        }
        theme::hint("Green at this frame rate and up, amber down to 60 % of it, red below. Your monitor's refresh rate "
                    "is a good pick.");
    }
    theme::heading("Layout");
    if (layout_.settings(settings(), label_, frameTime_ || lows_)) saved();
    theme::heading("Updates");
    pick("pace", paces, pace_, "pace");
    theme::hint("How often the numbers change: four, two or one time a second. The graph follows every frame.");
}

static const i18n::Entry german[] = {
    {"1% low window", "Zeitraum für 1-%-Lows"},
    {"Red bars above", "Rote Balken ab"},
    {"200% means a frame took twice as long as average.", "200 % bedeutet die doppelte durchschnittliche Bildzeit."},
    {"Uses up to 2048 recent frames. A large gap below the FPS indicates uneven frame times.",
     "Misst bis zu 2048 Bilder. Ein großer Abstand zur FPS-Zahl weist auf ungleichmäßige Bildzeiten hin."},
    {"Frames per second, frame time and stutters.", "Bilder pro Sekunde, Frametime und Ruckler."},
    {"Shows your frames per second, and if you like the time a frame takes, your 1 % lows and a graph of the "
     "last frames, where every stutter sticks out. It reads the frames the game presents anyway, so measuring "
     "costs nothing.",
     "Zeigt deine Bilder pro Sekunde und auf Wunsch, wie lange ein Bild dauert, deine 1 % Lows und eine Kurve der "
     "letzten Bilder, in der jeder Ruckler heraussticht. Es liest die Bilder, die das Spiel sowieso zeigt, das Messen "
     "kostet also nichts."},
    {"Show", "Anzeigen"},
    {"FPS label", "FPS-Beschriftung"},
    {"Frame time", "Frametime"},
    {"1 % lows", "1 % Lows"},
    {"The frame rate your slowest frames of the last three seconds would give. A 1 % low far under the FPS "
     "is a stutter you feel.",
     "Die Bildrate, die deine langsamsten Bilder der letzten drei Sekunden ergeben würden. Liegt sie weit unter den "
     "FPS, spürst du einen Ruckler."},
    {"Frame graph", "Frame-Kurve"},
    {"Every frame of the last moment as a bar. A frame twice as long as the average turns red.",
     "Jedes Bild der letzten Momente als Balken. Ein Bild, das doppelt so lange dauert wie der Schnitt, wird rot."},
    {"Look", "Aussehen"},
    {"Bar", "Balken"},
    {"Text only", "Nur Text"},
    {"White", "Weiß"},
    {"Accent", "Akzent"},
    {"By speed", "Nach Tempo"},
    {"Green from", "Grün ab"},
    {"%d FPS", "%d FPS"},
    {"Green at this frame rate and up, amber down to 60 % of it, red below. Your monitor's refresh rate "
     "is a good pick.",
     "Grün ab dieser Bildrate, gelb bis 60 % davon, darunter rot. Die Bildwiederholrate deines Monitors ist eine "
     "gute Wahl."},
    {"Layout", "Anordnung"},
    {"Updates", "Aktualisierung"},
    {"Fast", "Schnell"},
    {"Normal", "Normal"},
    {"Calm", "Ruhig"},
    {"How often the numbers change: four, two or one time a second. The graph follows every frame.",
     "Wie oft sich die Zahlen ändern: vier-, zwei- oder einmal pro Sekunde. Die Kurve folgt jedem Bild."},
};
static const i18n::Table table(german);
