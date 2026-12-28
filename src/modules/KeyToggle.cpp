#include "KeyToggle.hpp"
#include "core/GameKeys.hpp"
#include "core/Lang.hpp"
#include "core/Locale.hpp"
#include "core/Log.hpp"
#include "game/Equipment.hpp"
#include "game/Game.hpp"
#include "game/World.hpp"
#include "hook/Input.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <span>

namespace {

constexpr const char* ways[] = {"Tap", "Double tap", "Always"};
constexpr const char* words[] = {"off", "on", "held", "always"};
constexpr int flagBits[] = {3, 1};

}

KeyToggle::KeyToggle(std::string name, std::string about, int which, readout::Slot slot)
    : Module(std::move(name), std::move(about)), which_(which), slot_(slot) {
    readout::enlist(slot, {this, &place_, &layout_, [this](const readout::Sheet& s) { return measure(s); },
                           [this](ImDrawList* d, const readout::Sheet& s, ImVec2 at, ImVec2 size, float alpha, bool sample) {
                               paint(d, s, at, size, alpha, sample);
                           }});
    world::onTick([this](uintptr_t player) { tick(player); }, which == input::SprintLatch ? "Toggle Sprint tick" : "Toggle Sneak tick");
}

KeyToggle::~KeyToggle() { input::setLatch(which_, input::LatchMode::Hold, {}); }

void KeyToggle::sync() {
    const int way = way_;
    const auto mode = !enabled() ? input::LatchMode::Hold : way == Always ? input::LatchMode::Always : input::LatchMode::Toggle;
    input::setLatch(which_, mode, {hold_ ? unsigned(holdMs_.load()) : 0u, way == DoubleTap ? unsigned(doubleMs_.load()) : 0u, ends_.load()});
}

void KeyToggle::readSettings() {
    way_ = std::clamp(setting("way", int(Tap)), int(Tap), which_ == input::SprintLatch ? int(Always) : int(DoubleTap));
    hold_ = setting("hold", true);
    holdMs_ = std::clamp(setting("holdMs", 300), 150, 800);
    doubleMs_ = std::clamp(setting("doubleMs", 300), 150, 600);
    ends_ = setting("ends", false);
    show_ = setting("show", true);
    showOff_ = setting("showOff", false);
    word_ = setting("word", true);
    color_ = std::clamp(setting("color", 1), 0, int(std::size(readout::colors)) - 1);
    own_.load(settings(), "colorCustom");
    readout::load(settings(), place_, layout_);
    sync();
}

void KeyToggle::onEnable() { sync(); }

void KeyToggle::onDisable() {
    input::setLatch(which_, input::LatchMode::Hold, {});
    shown_ = 0.f;
    readout::hide(slot_);
}

void KeyToggle::work() {
    static ULONGLONG next = 0;
    const ULONGLONG now = GetTickCount64();
    if (!enabled() || now < next) return;
    next = now + 3000;
    if (auto options = locale::newestOptions(); !options.empty()) gamekeys::refresh(options);
}

void KeyToggle::tick(uintptr_t player) {
    if (!enabled()) return;
    if (uintptr_t level = world::levelOf(player); level != level_) {
        if (std::exchange(level_, level) && which_ == input::SneakLatch) input::dropLatch(which_);
    }
    const bool moving = game::flag(equip::refOf(player), flagBits[which_]);
    moving_.store(moving, std::memory_order_relaxed);
    if (!moving || (state() != Tapped && state() != Kept)) return;
    static std::array<std::atomic<bool>, 2> told{};
    if (which_ == input::SprintLatch) logger::once(told[0], "toggle sprint: the game keeps the player sprinting with the key let go");
    else logger::once(told[1], "toggle sneak: the game keeps the player sneaking with the key let go");
}

KeyToggle::State KeyToggle::state() const {
    if (!input::latchDown(which_)) return Off;
    if (way_ == Always) return Kept;
    return input::latchTapped(which_) ? Tapped : Held;
}

const char* KeyToggle::label() const { return which_ == input::SprintLatch ? "Sprint" : "Sneak"; }

std::string KeyToggle::named() const { return layout_.name(i18n::tr(label())); }

ImVec2 KeyToggle::measure(const readout::Sheet& s) const {
    if (!word_) return readout::rowSize(s, "", readout::beginParts({{named(), "", false}}));
    ImVec2 most{};
    for (const char* word : words) {
        const ImVec2 size = readout::rowSize(s, named(), readout::beginParts({{i18n::tr(word), "", true}}));
        most = {std::max(most.x, size.x), std::max(most.y, size.y)};
    }
    return most;
}

void KeyToggle::paint(ImDrawList* d, const readout::Sheet& s, ImVec2 at, ImVec2 size, float alpha, bool sample) const {
    const State now = sample ? (way_ == Always ? Kept : Tapped) : state();
    const float in = sample ? 1.f : shown_;
    at.x += std::round((1.f - in) * 8.f * s.k) * (readout::onRight(at, size) ? 1.f : -1.f);
    alpha *= in;
    const bool moves = sample || moving_.load(std::memory_order_relaxed);
    readout::plate(d, s, slot_, at, size, alpha, s.boxed && s.face.style <= look::Soft && moves && now != Off ? 0.5f : 0.f);
    const ImU32 lit = color_ == 1 ? theme::accent2(1.f) : color_ == 2 ? theme::rgba(own_.rgb(), 1.f) : look::ink(s.face, s.boxed);
    const ImU32 tone = now == Off ? look::fade(look::quiet(s.face, s.boxed), 0.7f) : lit;
    if (word_) readout::row(d, s, at, size, alpha, named(), readout::beginParts({{i18n::tr(words[now]), "", true, tone}}));
    else readout::row(d, s, at, size, alpha, "", readout::beginParts({{named(), "", false, tone}}));
}

bool KeyToggle::draws() const { return show_ && place_.visible() && (shown_ > 0.f || showOff_ || input::latchDown(which_)); }

void KeyToggle::onFrame(ImDrawList* draw) {
    const float step = ImGui::GetIO().DeltaTime / 0.12f;
    const bool want = show_ && (showOff_ || state() != Off);
    shown_ = want ? std::min(1.f, shown_ + step) : std::max(0.f, shown_ - step);
    if (shown_ <= 0.f || !place_.visible()) return readout::hide(slot_);
    readout::show(slot_, draw);
}

void KeyToggle::drawSettings() {
    const bool sprint = which_ == input::SprintLatch;
    theme::heading("Switching");
    pick(nullptr, "way", std::span(ways, sprint ? 3u : 2u), way_);
    if (way_ == Always) theme::warning("Some servers, such as The Hive, forbid automatic sprinting. Pick another way there.");
    else {
        flag(endsLabel(), ends_, "ends", endsNote());
        flag("A long press is an ordinary hold", hold_, "hold", "Hold the key a little longer and it lets go with your finger, like without Facet.");
    }
    const auto game = gamekeys::current();
    const auto& codes = sprint ? game.sprint : game.sneak;
    theme::stat(sprint ? "Sprint key" : "Sneak key", codes[0] ? theme::keyName(codes[0]) : i18n::tr("no key"), codes[0] ? 0 : theme::amber(1.f));
    if (!codes[0])
        theme::warning("This action has no key in the game's settings, or a mouse button. Give it a key there and Facet picks it up by itself.");
    else theme::tooltip("Facet reads it from the game's own settings and follows when you change it there.");

    theme::heading("Display");
    flag("Show on screen", show_, "show");
    if (!show_) return;
    flag("Also while it is off", showOff_, "showOff");
    flag("Say whether it is on, held or always", word_, "word");
}

void KeyToggle::drawText() {
    theme::heading("Text");
    if (layout_.alignRow(settings(), place_)) saved();
    ink("Text color", "color", readout::colors, color_, own_);
    if (layout_.nameRows(settings(), place_.face(), i18n::tr(label()), word_)) saved();
}

void KeyToggle::drawRare() {
    if (way_ == DoubleTap)
        number("Second tap within", doubleMs_, "doubleMs", 150, 600, "%d ms", "One press stays an ordinary press, two quick ones keep the key down for you.");
    if (way_ != Always && hold_) number("Long from", holdMs_, "holdMs", 150, 800, "%d ms", "How long you press the key until it counts as a hold.");
    if (layout_.smallRow(settings())) saved();
}

ToggleSprint::ToggleSprint()
    : KeyToggle("Toggle Sprint",
                "Tap your sprint key once and you keep sprinting until you tap it again, or sprint always. Facet only keeps the "
             "game's own key down for you.",
                input::SprintLatch, readout::SprintSlot) {
    present("Toggle Sprint", "Combat", "sprint", "Sprint with a tap, no holding.");
}

void ToggleSprint::readSettings() {
    if (auto& s = settings(); s.contains("sprint")) {
        const int sprint = config::read(s, "sprint", 1);
        if (sprint == 2) s["way"] = int(Always);
        if (config::read(s, "sneak", 0) == 1 && config::read(config::module(name()), "enabled", false) && !config::root()["modules"].contains("Toggle Sneak"))
            config::module("Toggle Sneak")["enabled"] = true;
        if (sprint == 0) config::module(name())["enabled"] = false;
        s.erase("sprint");
        s.erase("sneak");
        config::touch();
    }
    KeyToggle::readSettings();
}

const char* ToggleSprint::endsLabel() const { return "Stop when you stop walking"; }
const char* ToggleSprint::endsNote() const { return "Letting go of your forward key ends it, so you never sprint off an edge with the next step."; }

ToggleSneak::ToggleSneak()
    : KeyToggle("Toggle Sneak",
                "Tap your sneak key once and you keep sneaking until you tap it again. Facet only keeps the game's own key down "
             "for you and lets go while a screen is open.",
                input::SneakLatch, readout::SneakSlot) {
    present("Toggle Sneak", "Combat", "sneak", "Sneak with a tap, no holding.");
}

const char* ToggleSneak::endsLabel() const { return "Jump and sprint end it too"; }
const char* ToggleSneak::endsNote() const { return "Pressing your jump or sprint key stands you up at once, without a second tap."; }

static const i18n::Entry german[] = {
    {"Sprint with a tap, no holding.", "Sprinten per Tipp statt Halten."},
    {"Sneak with a tap, no holding.", "Schleichen per Tipp statt Halten."},
    {"Sprint", "Sprinten"},
    {"Sneak", "Schleichen"},
    {"Tap", "Antippen"},
    {"Double tap", "Doppelt tippen"},
    {"Always", "Immer"},
    {"Some servers, such as The Hive, forbid automatic sprinting. Pick another way there.",
     "Manche Server verbieten automatisches Sprinten, zum Beispiel The Hive. Nimm dort eine andere Art."},
    {"off", "aus"},
    {"on", "an"},
    {"held", "gehalten"},
    {"always", "immer"},
    {"Second tap within", "Zweiter Tipp innerhalb"},
    {"One press stays an ordinary press, two quick ones keep the key down for you.",
     "Einmal drücken bleibt normales Drücken, zweimal schnell hält die Taste für dich."},
    {"A long press is an ordinary hold", "Lang drücken ist normales Halten"},
    {"Hold the key a little longer and it lets go with your finger, like without Facet.",
     "Hältst du die Taste etwas länger, lässt sie mit deinem Finger los, wie ohne Facet."},
    {"Long from", "Lang ab"},
    {"Stop when you stop walking", "Beim Stehenbleiben aufhören"},
    {"Letting go of your forward key ends it, so you never sprint off an edge with the next step.",
     "Lässt du die Vorwärts-Taste los, ist es vorbei. So sprintest du mit dem nächsten Schritt nicht über eine Kante."},
    {"Jump and sprint end it too", "Springen und Sprinten beenden es auch"},
    {"Pressing your jump or sprint key stands you up at once, without a second tap.",
     "Drückst du Springen oder Sprinten, stehst du sofort auf, ohne zweiten Tipp."},
    {"Sprint key", "Sprint-Taste"},
    {"Sneak key", "Schleich-Taste"},
    {"no key", "keine Taste"},
    {"This action has no key in the game's settings, or a mouse button. Give it a key there and Facet picks it up by itself.",
     "Diese Aktion hat in den Spieleinstellungen keine Taste oder liegt auf einer Maustaste. Gib ihr dort eine Taste, "
     "Facet übernimmt sie von selbst."},
    {"Facet reads it from the game's own settings and follows when you change it there.",
     "Facet liest sie aus den Einstellungen des Spiels und zieht mit, wenn du sie dort änderst."},
    {"Display", "Anzeige"},
    {"Show on screen", "Auf dem Bildschirm zeigen"},
    {"Text color", "Textfarbe"},
    {"Also while it is off", "Auch wenn es aus ist"},
    {"Say whether it is on, held or always", "Dazuschreiben: an, gehalten oder immer"},
    {"Tap your sprint key once and you keep sprinting until you tap it again, or sprint always. Facet only keeps the game's "
     "own key down for you.",
     "Tippe deine Sprint-Taste einmal an und du sprintest, bis du sie wieder antippst, oder du sprintest immer. Facet hält "
     "dafür nur die Taste des Spiels für dich gedrückt."},
    {"Tap your sneak key once and you keep sneaking until you tap it again. Facet only keeps the game's own key down for you "
     "and lets go while a screen is open.",
     "Tippe deine Schleich-Taste einmal an und du schleichst, bis du sie wieder antippst. Facet hält dafür nur die Taste des "
     "Spiels für dich gedrückt und lässt los, solange ein Bildschirm offen ist."},
    {"Switching", "Umschalten"},
    {"How long you press the key until it counts as a hold.", "Wie lange du die Taste drückst, bis es als Halten zählt."},
};
static const i18n::Table table(german);
