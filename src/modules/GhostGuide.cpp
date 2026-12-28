#include "GhostGuide.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "hook/Input.hpp"
#include "hook/PostFx.hpp"
#include "ui/Frost.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <span>
#include <string_view>

namespace {

constexpr float walkFor = 10.f, idle = 0.2f, patience = 180.f, blink = 0.25f, settleFor = 0.5f, flashFor = 0.35f, endFor = 9.f;
constexpr float enough = 0.03f, moves = 0.006f;
constexpr int mostBright = 4, mostDark = 2;
constexpr int keys[] = {'1', '2', '3', VK_ESCAPE};

float scale() { return ui::scale() * 1.3f; }

std::atomic<int> pressedKey{0};
void onKey(int vk) { pressedKey.store(vk, std::memory_order_release); }

float towards(float light, float want) { return std::log(want) / std::log(std::clamp(light, 0.01f, 0.95f)); }

ImVec2 size(ImFont* f, float px, std::string_view t) { return f->CalcTextSizeA(px, FLT_MAX, 0.f, t.data(), t.data() + t.size()); }

float wrapped(ImDrawList* d, ImVec2 p, float width, float px, ImU32 color, std::string_view t) {
    ImFont* f = theme::regular();
    const float line = std::round(px * 1.4f);
    float y = p.y;
    for (const char *at = t.data(), *end = at + t.size(); at < end;) {
        const char* cut = f->CalcWordWrapPosition(px, at, end, width);
        if (cut == at) cut = end;
        if (d) d->AddText(f, px, {std::round(p.x), std::round(y + (line - px) * 0.5f)}, color, at, cut);
        y += line;
        for (at = cut; at < end && *at == ' ';) at++;
    }
    return y - p.y;
}

ImVec2 cap(ImDrawList* d, ImVec2 p, std::string_view key, float px, float lit) {
    const float sc = scale(), inset = std::round(px * 0.6f), foot = std::max(1.f, std::round(2.f * sc));
    const ImVec2 t = size(theme::mono(), px, key), box{std::round(std::max(t.x, px * 0.6f) + inset * 2.f), std::round(px * 1.65f)};
    if (!d) return box;
    const ImVec2 b{p.x + box.x, p.y + box.y};
    d->AddRectFilled({p.x - 1.f, p.y - 1.f}, {b.x + 1.f, b.y + 1.f}, theme::rgba(0x050406, 1.f));
    d->AddRectFilled(p, b, lit > 0.f ? theme::accent(1.f) : theme::rgba(0x2C2830, 1.f));
    d->AddRectFilled({p.x, b.y - foot}, b, theme::rgba(0x000000, 0.35f));
    d->AddText(theme::mono(), px, {std::round(p.x + (box.x - t.x) * 0.5f), std::round(p.y + (box.y - foot - t.y) * 0.5f)}, lit > 0.f ? theme::onAccent(1.f) : theme::text(1.f), key.data(), key.data() + key.size());
    return box;
}

struct Choice {
    const char *key, *label;
    bool lit = false;
};

struct Plate {
    std::string title, state, line, note;
    std::span<const Choice> choices;
    float left = 0.f;
    bool stops = true;
};

float place(ImDrawList* d, const Plate& p) {
    const float sc = scale(), pad = std::round(18.f * sc), gap = std::round(10.f * sc), head = std::round(36.f * sc);
    const float px = std::round(16.f * sc), small = std::round(13.f * sc), keyPx = std::round(15.f * sc);
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    const float w = std::round(std::min(600.f * sc, screen.x - pad * 2.f)), inner = w - pad * 2.f;
    const std::string stop = p.stops ? i18n::tr("Stop searching") : "";
    const float choices = p.choices.empty() ? 0.f : std::round(keyPx * 1.65f) + gap;
    const float foot = p.stops ? std::round(small * 1.65f) + gap : 0.f;
    const float tall = head + pad * 0.7f + wrapped(nullptr, {}, inner, px, 0, p.line) + (p.note.empty() ? 0.f : wrapped(nullptr, {}, inner, small, 0, p.note) + gap * 0.5f) +
                       choices + foot + pad * 0.7f;
    const ImVec2 a{std::round((screen.x - w) * 0.5f), std::round(92.f * sc)}, b{a.x + w, std::round(a.y + tall)};
    theme::card(d, a, b, head, p.left);

    const float titlePx = std::round(15.5f * sc);
    const ImVec2 st = size(theme::regular(), small, p.state);
    d->AddText(theme::regular(), small, {std::round(b.x - pad - st.x), std::round(a.y + (head - st.y) * 0.5f)}, theme::muted(1.f), p.state.data(), p.state.data() + p.state.size());
    theme::write(d, theme::bold(), titlePx, {a.x + pad, std::round(a.y + (head - titlePx) * 0.5f - sc)}, theme::text(1.f), p.title, inner - st.x - gap);

    float y = a.y + head + pad * 0.7f;
    y += wrapped(d, {a.x + pad, y}, inner, px, theme::text(1.f), p.line);
    if (!p.note.empty()) y += gap * 0.5f + wrapped(d, {a.x + pad, y + gap * 0.5f}, inner, small, theme::amber(1.f), p.note);
    if (!p.choices.empty()) {
        y += gap;
        const float third = inner / float(p.choices.size());
        for (size_t i = 0; i < p.choices.size(); i++) {
            const Choice& c = p.choices[i];
            const std::string_view label = i18n::tr(c.label);
            const float capW = cap(nullptr, {}, c.key, keyPx, 0.f).x, labelW = size(theme::regular(), keyPx, label).x, all = capW + gap + labelW;
            const float free = third - all, x = std::round(a.x + pad + third * float(i) + (i == 0 ? 0.f : i + 1 == p.choices.size() ? free : free * 0.5f));
            const ImVec2 box = cap(d, {x, y}, c.key, keyPx, c.lit ? 1.f : 0.f);
            d->AddText(theme::regular(), keyPx, {x + box.x + gap, std::round(y + (box.y - keyPx) * 0.5f - sc)}, c.lit ? theme::accent2(1.f) : theme::text(1.f), label.data(), label.data() + label.size());
        }
        y += std::round(keyPx * 1.65f);
    }
    if (p.stops) {
        y += gap;
        const float word = std::round(11.f * sc);
        const ImVec2 box = cap(d, {a.x + pad, y}, "Esc", word, 0.f);
        d->AddText(theme::regular(), small, {a.x + pad + box.x + gap * 0.7f, std::round(y + (box.y - small) * 0.5f - sc)}, theme::muted(1.f), stop.data(), stop.data() + stop.size());
    }
    return b.y;
}

}

void GhostGuide::begin(const Setup& setup, bool fromMenu) {
    setup_ = setup;
    fromMenu_ = fromMenu;
    paused_ = showing_ = differs_ = false;
    walked_ = still_ = away_ = since_ = shown_ = time_ = 0.f;
    light_ = -1.f;
    frames_ = asked_ = total_ = chosen_ = lights_ = 0;
    note_.clear();
    pressedKey = 0;
    step_ = Step::walk;
    logger::info("anti ghosting: the search starts");
}

float GhostGuide::done() const {
    switch (step_) {
    case Step::walk: return 0.4f * std::min(walked_ / walkFor, 1.f);
    case Step::bright: return 0.4f + 0.1f * float(std::min(asked_, mostBright));
    case Step::dark: return 0.8f + 0.1f * float(std::min(asked_, mostDark));
    default: return 1.f;
    }
}

void GhostGuide::rest() {
    postfx::compare(nullptr);
    input::returnKeys();
    showing_ = false;
}

void GhostGuide::halt() {
    if (step_ == Step::off) return;
    rest();
    step_ = Step::off;
}

GhostGuide::Answer GhostGuide::finish(End how, std::string title, std::string line) {
    rest();
    title_ = std::move(title);
    line_ = std::move(line);
    since_ = 0.f;
    step_ = Step::end;
    return {how, fit_};
}

void GhostGuide::ask(Job job) {
    showing_ = false;
    pace_ = frames_ ? time_ / float(frames_) : 1.f / float(setup_.hz);
    job_.store(job, std::memory_order_release);
}

void GhostGuide::work() {
    const Job job = job_.load(std::memory_order_acquire);
    if (job == Job::none) return;
    const float refresh = 1.f / float(setup_.hz);
    if (job == Job::bright) seek_ = ghost::Seek::bright(refresh, pace_, 0.2f, setup_.sharp);
    if (job == Job::dark) seek_ = ghost::Seek::darkness(refresh, pace_, fit_.response, setup_.sharp);
    if (seek_) pair_ = seek_->next();
    job_.store(Job::none, std::memory_order_release);
}

void GhostGuide::turn(Step to) {
    const bool bright = to == Step::bright;
    asked_ = 0;
    power_ = 1.f;
    const float light = light_ < 0.f ? 0.4f : light_;
    if (bright && light < 0.3f) power_ = std::clamp(towards(light, 0.4f), 0.35f, 1.f);
    if (!bright && light > 0.14f) power_ = std::clamp(towards(light, 0.11f), 1.f, 5.f);
    step_ = to;
    ask(bright ? Job::bright : Job::dark);
}

void GhostGuide::show() {
    if (!showing_) {
        swapped_ = (GetTickCount64() >> 4 & 1) != 0;
        showing_ = true;
        shown_ = 0.f;
        pressedKey = 0;
    }
    const ghost::Fit &one = seek_->at(swapped_ ? pair_.b : pair_.a), &other = seek_->at(swapped_ ? pair_.a : pair_.b);
    postfx::Trial t;
    t.response[0] = one.response, t.response[1] = other.response;
    t.dark[0] = one.dark, t.dark[1] = other.dark;
    t.sharp = setup_.sharp;
    t.room = setup_.room;
    t.match = setup_.match;
    t.power = power_;
    postfx::compare(&t);
}

GhostGuide::Answer GhostGuide::answer(int key) {
    using ghost::Vote;
    const Vote v = key == '2' ? Vote::same : (key == '1') != swapped_ ? Vote::first : Vote::second;
    differs_ |= v != Vote::same;
    seek_->vote(pair_, v);
    chosen_ = key;
    since_ = 0.f;
    asked_++;
    total_++;
    const bool bright = step_ == Step::bright;
    if (asked_ < (bright ? mostBright : mostDark) && (asked_ < (bright ? 2 : 1) || seek_->doubt() > enough)) {
        ask(Job::next);
        return {};
    }
    fit_ = seek_->best();
    if (bright) {
        turn(Step::dark);
        return {};
    }
    fit_.response = std::clamp(std::round(fit_.response * 2.f) * 0.5f, 1.f, 30.f);
    fit_.dark = std::round(fit_.dark * 20.f) / 20.f;
    const float fps = 1.f / pace_;
    if (postfx::blurring()) note_ = i18n::tr("Motion Blur is on, so Anti Ghosting rests. Switch it off to see your setting.");
    else if (fps < float(setup_.hz) * 0.5f) note_ = i18n::fmt("You had {:.0f} FPS at {} Hz. With so few the push fades, more FPS help first.", fps, setup_.hz);
    if (!differs_) return finish(End::same, i18n::tr("No difference for you"), i18n::tr("Every pair looked the same to you, so your setting stays as it was."));
    logger::info("anti ghosting: the search is over, {} FPS at {} Hz", int(fps), setup_.hz);
    return finish(End::found, i18n::tr("Found and switched on"),
                  i18n::fmt("{:.1f} ms looked best to you, and {:.0f} % slower in the dark. It is saved as the profile For my monitor.", fit_.response, fit_.dark * 100.f));
}

void GhostGuide::watch(float dt) {
    time_ += dt;
    frames_++;
    const bool moving = input::walkingKeysHeld() || frost::motion() > moves;
    still_ = moving ? 0.f : still_ + dt;
    if (step_ != Step::walk) return;
    walked_ += dt * (still_ < 0.5f ? 1.f : idle);
    if (const float now = frost::mean(); now >= 0.f) {
        lights_ = std::min(lights_ + 1, 600);
        light_ = lights_ == 1 ? now : light_ + (now - light_) / float(lights_);
    }
}

GhostGuide::Answer GhostGuide::frame(ImDrawList* d, int hz) {
    if (job_.load(std::memory_order_acquire) == Job::none) setup_.hz = hz;
    const float dt = ImGui::GetIO().DeltaTime;
    since_ += dt;
    if (step_ == Step::end) {
        if (since_ > endFor) step_ = Step::off;
        else if (!ui::menuOpen()) drawEnd(d);
        return {};
    }
    frost::use();
    if (ui::menuOpen() || !input::gameMouse()) {
        if (!std::exchange(paused_, true)) rest();
        away_ += dt;
        if (away_ > patience) halt();
        else if (!ui::menuOpen() && away_ > blink) place(d, {i18n::tr("Paused"), {}, i18n::tr("The search goes on as soon as you are back in the game."), {}, {}, done(), false});
        return {};
    }
    if (std::exchange(paused_, false)) pressedKey = 0;
    away_ = 0.f;
    input::borrowKeys(keys, onKey);
    const int key = pressedKey.exchange(0, std::memory_order_acquire);
    if (key == VK_ESCAPE) return finish(End::stopped, i18n::tr("Stopped"), i18n::tr("Your setting is as it was."));
    watch(dt);
    if (step_ == Step::walk) {
        drawWalk(d);
        if (walked_ >= walkFor) turn(Step::bright);
        return {};
    }
    if (job_.load(std::memory_order_acquire) == Job::none && (!chosen_ || since_ > flashFor)) {
        chosen_ = 0;
        show();
        shown_ += dt;
        if (key && shown_ > settleFor)
            if (const Answer a = answer(key); step_ == Step::end) return a;
    }
    drawQuestion(d);
    return {};
}

void GhostGuide::drawWalk(ImDrawList* d) const {
    place(d, {i18n::tr(fromMenu_ ? "The menu closed on purpose" : "Finding your setting"), {},
              i18n::tr("Fly or run past blocks, a torch or trees against the sky, and look around. After about 10 seconds you compare two pictures."),
              still_ > 2.5f ? i18n::tr("Move, or there is nothing to see.") : "", {}, done(), true});
}

void GhostGuide::drawQuestion(ImDrawList* d) const {
    const float sc = scale();
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    const bool flash = chosen_ != 0;
    const Choice choices[] = {{"1", "Left", chosen_ == '1'}, {"2", "No difference", chosen_ == '2'}, {"3", "Right", chosen_ == '3'}};
    const float mid = std::round(screen.x * 0.5f), half = std::max(1.f, std::round(sc));
    if (showing_ || flash) {
        d->AddRectFilled({mid - half * 2.f, 0.f}, {mid + half * 2.f, screen.y}, theme::rgba(0x050406, 0.55f));
        d->AddRectFilled({mid - half, 0.f}, {mid + half, screen.y}, theme::accent(0.9f));
    }
    std::string note;
    if (still_ > 1.5f) note = i18n::tr("Move, or there is nothing to see.");
    else if (power_ > 1.05f) note = i18n::tr("Facet makes the picture darker for this part, like in a cave.");
    else if (power_ < 0.95f) note = i18n::tr("Facet makes the picture brighter for this part.");
    const float under = place(d, {i18n::tr("Which side looks better?"), i18n::fmt("Question {}", total_ + (flash ? 0 : 1)),
                                  i18n::tr("Keep moving and follow a block with your eyes. Better is the side with the shorter trail and without a bright or dark rim."), note,
                                  choices, done(), true});
    const float px = std::round(26.f * sc);
    const float y = std::round(under + 26.f * sc);
    for (const int side : {0, 1}) {
        const char* key = side ? "3" : "1";
        const ImVec2 box = cap(nullptr, {}, key, px, 0.f);
        cap(d, {std::round(screen.x * (side ? 0.75f : 0.25f) - box.x * 0.5f), y}, key, px, chosen_ == (side ? '3' : '1') ? 1.f : 0.f);
    }
}

void GhostGuide::drawEnd(ImDrawList* d) {
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, std::clamp((endFor - since_) / 0.3f, 0.f, 1.f));
    place(d, {title_, {}, line_, note_, {}, 1.f - since_ / endFor, false});
    ImGui::PopStyleVar();
}

static const i18n::Entry german[] = {
    {"Stop searching", "Suche beenden"},
    {"Motion Blur is on, so Anti Ghosting rests. Switch it off to see your setting.", "Motion Blur ist an, darum ruht Anti Ghosting. Schalte es aus, damit deine Einstellung wirkt."},
    {"You had {:.0f} FPS at {} Hz. With so few the push fades, more FPS help first.", "Du hattest {:.0f} FPS bei {} Hz. Bei so wenigen lässt der Schubs nach, mehr FPS helfen zuerst."},
    {"No difference for you", "Kein Unterschied für dich"},
    {"Every pair looked the same to you, so your setting stays as it was.", "Alle Paare sahen für dich gleich aus, darum bleibt deine Einstellung, wie sie war."},
    {"Found and switched on", "Gefunden und eingeschaltet"},
    {"{:.1f} ms looked best to you, and {:.0f} % slower in the dark. It is saved as the profile For my monitor.",
     "Für dich sahen {:.1f} ms am besten aus, im Dunkeln {:.0f} % langsamer. Gespeichert als Profil „Für meinen Monitor“."},
    {"Paused", "Pause"},
    {"The search goes on as soon as you are back in the game.", "Die Suche geht weiter, sobald du wieder im Spiel bist."},
    {"Stopped", "Abgebrochen"},
    {"Your setting is as it was.", "Deine Einstellung ist wie vorher."},
    {"The menu closed on purpose", "Das Menü ist mit Absicht zu"},
    {"Finding your setting", "Deine Einstellung finden"},
    {"Fly or run past blocks, a torch or trees against the sky, and look around. After about 10 seconds you compare two pictures.",
     "Flieg oder lauf an Blöcken, einer Fackel oder Bäumen vor dem Himmel vorbei und schau dich um. Nach rund 10 Sekunden vergleichst du zwei Bilder."},
    {"Move, or there is nothing to see.", "Beweg dich, im Stehen sieht man nichts."},
    {"Which side looks better?", "Welche Seite sieht besser aus?"},
    {"Left", "Links"},
    {"No difference", "Kein Unterschied"},
    {"Right", "Rechts"},
    {"Question {}", "Frage {}"},
    {"Keep moving and follow a block with your eyes. Better is the side with the shorter trail and without a bright or dark rim.",
     "Beweg dich weiter und verfolge einen Block mit den Augen. Besser ist die Seite mit der kürzeren Schliere und ohne helle oder dunkle Kante."},
    {"Facet makes the picture darker for this part, like in a cave.", "Für diesen Teil macht Facet das Bild dunkler, wie in einer Höhle."},
    {"Facet makes the picture brighter for this part.", "Für diesen Teil macht Facet das Bild heller."},
};
static const i18n::Table table(german);
