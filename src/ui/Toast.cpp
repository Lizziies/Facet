#include "Toast.hpp"
#include "Logo.hpp"
#include "Theme.hpp"
#include "Ui.hpp"
#include "core/Config.hpp"
#include "core/Lang.hpp"
#include "modules/Module.hpp"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <vector>

namespace toast {

namespace {

constexpr float fadeIn = 0.16f, fadeOut = 0.24f;
constexpr size_t most = 4;

enum class State { on, off, grey, news };

struct Card {
    const Module* module;
    std::string title, line;
    State state;
    float hold, wait, age = 0.f, y = -1.f;
};

std::vector<Card> cards;
std::atomic<int> count{0};

float smooth(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

const char* stateText(State s) {
    switch (s) {
    case State::on: return i18n::tr("On");
    case State::off: return i18n::tr("Off");
    case State::grey: return i18n::tr("Not available");
    default: return "";
    }
}

void push(Card c) {
    if (cards.size() >= most) cards.erase(cards.begin());
    cards.push_back(std::move(c));
    count = int(cards.size());
}

ImVec2 measure(ImFont* f, float size, const std::string& t) { return f->CalcTextSizeA(size, FLT_MAX, 0.f, t.c_str()); }

}

void switched(const Module* m) {
    if (!notices()) return;
    State s = !m->available() ? State::grey : m->enabled() ? State::on : State::off;
    for (auto& c : cards) {
        if (c.module != m) continue;
        c.state = s;
        // a card already on screen stays put and only starts its time again
        c.age = std::min(c.age, fadeIn);
        return;
    }
    push({m, m->title(), {}, s, 1.6f, 0.f});
}

void say(std::string title, std::string line, float delay) { push({nullptr, std::move(title), std::move(line), State::news, 7.f, delay}); }

bool active() { return count.load(std::memory_order_relaxed) > 0; }

bool notices() { return config::read(config::root(), "keyNotices", true); }

void setNotices(bool on) {
    if (on) config::root().erase("keyNotices");
    else config::root()["keyNotices"] = false;
    config::touch();
}

void frame() {
    if (cards.empty()) return;
    float sc = ui::scale(), dt = ImGui::GetIO().DeltaTime;
    ImDrawList* d = ImGui::GetForegroundDrawList();
    ImVec2 screen = ImGui::GetIO().DisplaySize;
    float margin = std::round(22.f * sc), gap = std::round(8.f * sc), padX = std::round(14.f * sc);
    float titleSize = 14.5f * sc, lineSize = 12.5f * sc, stateSize = 12.f * sc, mark = std::round(13.f * sc);
    float sh = std::max(2.f, std::round(3.f * sc)), dot = std::round(6.f * sc);
    float bottom = screen.y - margin;

    for (auto it = cards.rbegin(); it != cards.rend(); ++it) {
        Card& c = *it;
        if (c.wait > 0.f) {
            c.wait -= dt;
            continue;
        }
        c.age += dt;
        bool news = c.state == State::news;
        ImVec2 tt = measure(theme::bold(), titleSize, c.title);
        float lineW = news ? measure(theme::regular(), lineSize, c.line).x : 0.f;
        std::string state = stateText(c.state);
        ImVec2 st = measure(theme::regular(), stateSize, state);
        float stateW = news ? 0.f : st.x + 14.f * sc;
        float h = std::round(news ? 56.f * sc : 40.f * sc);
        float textW = std::max(tt.x + (news ? 0.f : 18.f * sc + stateW), lineW);
        float w = std::round(std::max(200.f * sc, padX + mark + 11.f * sc + textW + padX));

        float in = smooth(c.age / fadeIn), out = smooth((c.age - fadeIn - c.hold) / fadeOut);
        float alpha = in * (1.f - out);
        float target = bottom - h;
        c.y = c.y < 0.f ? target : c.y + (target - c.y) * std::min(1.f, dt * 14.f);
        bottom -= (h + gap) * alpha;
        if (alpha <= 0.f) continue;

        float slide = (1.f - in + out) * 18.f * sc;
        ImVec2 a{std::round(screen.x - margin - w + slide), std::round(c.y)}, b{a.x + w, a.y + h};
        // square like the menu's panels: a black edge and a hard shadow to the right and below
        d->AddRectFilled({b.x + 1.f, a.y + sh}, {b.x + 1.f + sh, b.y + 1.f + sh}, theme::rgba(0x000000, 0.34f * alpha));
        d->AddRectFilled({a.x + sh, b.y + 1.f}, {b.x + 1.f, b.y + 1.f + sh}, theme::rgba(0x000000, 0.34f * alpha));
        d->AddRectFilled(a, b, theme::rgba(0x131116, 0.97f * alpha));
        d->AddRect({a.x - 1.f, a.y - 1.f}, {b.x + 1.f, b.y + 1.f}, theme::rgba(0x050406, alpha));
        bool lit = c.state == State::on || news;
        if (lit) d->AddRectFilled(a, {a.x + std::round(2.f * sc), b.y}, theme::accent(alpha));

        float titleY = news ? a.y + std::round(11.f * sc) : std::round((a.y + b.y - tt.y) * 0.5f);
        float markY = std::round(titleY + (tt.y - mark) * 0.5f);
        logo::crystal(d, {a.x + padX, markY}, mark, lit ? alpha : 0.55f * alpha);
        float tx = std::round(a.x + padX + mark + 11.f * sc);
        d->AddText(theme::bold(), titleSize, {tx, titleY}, theme::text(alpha), c.title.c_str());
        if (news) {
            d->AddText(theme::regular(), lineSize, {tx, std::round(titleY + tt.y + 3.f * sc)}, theme::muted(alpha), c.line.c_str());
            continue;
        }
        float sy = std::round((a.y + b.y) * 0.5f);
        float sx = std::round(b.x - padX - st.x);
        ImU32 ink = c.state == State::on ? theme::accent(alpha) : theme::muted(alpha);
        float dx = std::round(sx - 8.f * sc - dot * 0.5f), dy = std::round(sy - dot * 0.5f);
        d->AddRectFilled({dx, dy}, {dx + dot, dy + dot}, ink);
        d->AddText(theme::regular(), stateSize, {sx, std::round(sy - st.y * 0.5f)}, ink, state.c_str());
    }
    std::erase_if(cards, [](const Card& c) { return c.wait <= 0.f && c.age > fadeIn + c.hold + fadeOut; });
    count = int(cards.size());
}

}

static const i18n::Entry german[] = {
    {"On", "An"},
    {"Off", "Aus"},
    {"Not available", "Nicht verfügbar"},
};
static const i18n::Table table(german);
