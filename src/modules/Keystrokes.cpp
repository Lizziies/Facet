#include "Keystrokes.hpp"
#include "core/Lang.hpp"
#include "hook/Input.hpp"
#include "ui/Readout.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <cmath>
#include <span>
#include <string>

namespace {

constexpr const char* pressedColors[] = {"Contrast", "Accent", "Custom"};
constexpr const char* layouts[] = {"Like on the keyboard", "In one row"};
constexpr const char* faces[] = {"Letters", "Arrows", "Nothing on them"};
constexpr const char* lights[] = {"The whole key", "Only the frame"};
constexpr float keySize = 48.f, clickSize = 38.f, barSize = 22.f, moveSize = 26.f;

std::string shortName(int vk) {
    switch (vk) {
    case 0: return "-";
    case VK_SHIFT: return "Shift";
    case VK_CONTROL: return i18n::tr("Ctrl");
    case VK_MENU: return "Alt";
    case VK_UP: return i18n::tr("Up");
    case VK_DOWN: return i18n::tr("Down");
    case VK_LEFT: return i18n::tr("Left");
    case VK_RIGHT: return i18n::tr("Right");
    default: return theme::keyName(vk);
    }
}

void arrow(ImDrawList* d, ImVec2 mid, float reach, size_t way, ImU32 color) {
    constexpr ImVec2 to[] = {{0.f, -1.f}, {-1.f, 0.f}, {0.f, 1.f}, {1.f, 0.f}};
    const ImVec2 dir = to[way], side{-dir.y, dir.x};
    d->AddTriangleFilled(mid + dir * (reach * 0.75f), mid - dir * (reach * 0.55f) + side * reach, mid - dir * (reach * 0.55f) - side * reach, color);
}

}

Keystrokes::Keystrokes()
    : Module("Keystrokes",
             "Shows the keys you hold as they are set in Minecraft, and both mouse buttons with your clicks per second.") {
    present("Keystrokes", "HUD", "keys", "WASD, mouse and space bar.");
    hud::add({this, &place_, [this](float k) { return measure(k); }, [this](ImVec2) { return spot(); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, alpha, true); }});
}

void Keystrokes::readSettings() {
    keyFade_ = std::clamp(setting("keyFadeMs", 160), 40, 1000);
    clickFade_ = std::clamp(setting("clickFadeMs", 300), 40, 1000);
    mouse_ = setting("mouse", true);
    cps_ = setting("cps", true);
    space_ = setting("space", true);
    moves_ = setting("moves", false);
    walk_ = setting("walk", true);
    buttons_ = setting("buttons", true);
    layout_ = std::clamp(setting("layout", 0), 0, int(std::size(layouts)) - 1);
    faces_ = std::clamp(setting("faces", 0), 0, int(std::size(faces)) - 1);
    lights_ = std::clamp(setting("lights", 0), 0, int(std::size(lights)) - 1);
    letters_ = std::clamp(setting("letters", 0), 0, int(std::size(readout::colors)) - 1);
    letterOwn_.load(settings(), "lettersCustom");
    pressed_ = std::clamp(setting("pressed", 1), 0, int(std::size(pressedColors)) - 1);
    own_.load(settings(), "pressedCustom");
    gap_ = std::clamp(setting("gap", -1), -1, 20);
    if (setting("style", 0) == 1 && !settings().contains("look")) settings()["look"] = {{"boxAlpha", 28}, {"shine", 0}, {"shadow", 0}, {"frame", int(look::NoFrame)}};
    settings().erase("style");
    place_.load(settings());
}

void Keystrokes::onEnable() {
    input::countClicks(true);
    lastPress_ = {input::clicksSoFar(0), input::clicksSoFar(1)};
}

void Keystrokes::work() {
    const ULONGLONG now = GetTickCount64();
    if (!enabled() || now - readAt_ < 3000) return;
    readAt_ = now;
    if (auto options = locale::newestOptions(); !options.empty()) gamekeys::refresh(options);
}

void Keystrokes::onDisable() {
    input::countClicks(false);
    lit_.fill(0.f);
}

const Keystrokes::Labels& Keystrokes::labels() const {
    const gamekeys::Keys keys = gamekeys::current();
    const locale::Code language = i18n::current();
    if (labels_.language == language && labels_.keys == keys) return labels_;
    labels_ = {keys, language, {shortName(keys.forward[0]), shortName(keys.left[0]), shortName(keys.back[0]), shortName(keys.right[0]),
                                shortName(keys.sneak[0]), shortName(keys.sprint[0])}};
    return labels_;
}

int Keystrokes::between() const { return gap_ >= 0 ? gap_.load() : place_.face().keys; }

float Keystrokes::factor(float k) const { return k * std::max(place_.textMul(), place_.numberMul()); }

Keystrokes::Board Keystrokes::board(float k) const {
    const float f = factor(k), key = std::round(keySize * f), gap = std::round(float(between()) * k);
    const bool row = layout_ == 1, walk = walk_ || !(mouse_ || moves_ || space_);
    Board b;
    ImVec2 at{};
    auto add = [&](Key which, ImVec2 p, ImVec2 size) {
        b.cells[b.count++] = {which, p, size};
        b.size = {std::max(b.size.x, p.x + size.x), std::max(b.size.y, p.y + size.y)};
    };
    auto next = [&](Key which, float wide) {
        add(which, {at.x, 0.f}, {std::round(wide), key});
        at.x = b.size.x + gap;
    };
    if (row) {
        if (walk)
            for (Key each : {Forward, Left, Back, Right}) next(each, key);
        if (mouse_) next(MouseLeft, key * 1.25f), next(MouseRight, key * 1.25f);
        if (moves_) next(Sneak, key * 1.35f), next(Sprint, key * 1.35f);
        if (space_) next(Jump, key * 2.f);
        return b;
    }
    const float w = key * 3.f + gap * 2.f, right = w - std::floor((w - gap) * 0.5f);
    auto pair = [&](Key one, Key two, float tall) {
        add(one, {0.f, at.y}, {std::floor((w - gap) * 0.5f), tall});
        add(two, {right, at.y}, {std::floor((w - gap) * 0.5f), tall});
        at.y += tall + gap;
    };
    if (walk) {
        const float step = key + gap;
        add(Forward, {step, 0.f}, {key, key});
        for (int i = 0; i < 3; i++) add(Key(Left + i), {step * float(i), step}, {key, key});
        at.y = step * 2.f;
    }
    if (mouse_) pair(MouseLeft, MouseRight, std::round(clickSize * f));
    if (moves_) pair(Sneak, Sprint, std::round(moveSize * f));
    if (space_) add(Jump, {0.f, at.y}, {w, std::round(barSize * f)});
    return b;
}

ImVec2 Keystrokes::spot() const {
    return {look::margin(), std::round(readout::below(118.f * ui::scale()))};
}

void Keystrokes::paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample) const {
    constexpr std::array<float, Keys> shown{0.92f, 0.f, 0.f, 0.f, 0.92f, 0.f, 0.f, 0.f, 0.92f};
    const auto& lit = sample ? shown : lit_;
    const look::Look& l = place_.face();
    const bool boxed = l.boxAlpha > 0, frames = lights_ == 1, bare = !boxed && l.style == look::Plain;
    const float f = factor(k);
    const ImU32 hue = pressed_ == 0 ? look::ink(l, boxed) : pressed_ == 2 ? theme::rgba(own_.rgb(), 1.f) : 0;
    const look::Type letter = look::title(l, 16.f * k * l.grown * place_.textMul()), name = look::title(l, 12.5f * k * l.grown * place_.textMul());
    const look::Type count = look::figures(l, (buttons_ ? 11.f : 15.f) * k * l.grown * place_.numberMul());
    const ImU32 ink = letters_ == 0 ? look::ink(l, boxed) : look::legible(l, boxed, letters_ == 1 ? theme::accent2(1.f) : theme::rgba(letterOwn_.rgb(), 1.f)), soft = look::quiet(l, boxed);
    const auto& texts = labels().text;

    for (const Board b = board(k); const Cell& c : std::span(b.cells).first(b.count)) {
        const float on = lit[c.key];
        look::Box box{at + c.at, at + c.at + c.size};
        box.lit = frames ? 0.f : on;
        box.flash = frames ? on : 0.f;
        box.hue = hue;
        if (!bare) look::box(d, l, box, k, alpha);
        const ImVec2 mid = (box.a + box.b) * 0.5f;
        const auto on_ = [&](ImU32 rest) { return frames || bare ? look::mix(rest, look::legible(l, boxed, hue ? hue : theme::accent2(1.f)), on) : look::onLit(l, on, rest, hue); };
        const auto write = [&](const look::Type& t, ImVec2 p, std::string_view text, ImU32 rest) {
            look::put(d, l, t, {p.x - look::width(t, text) * 0.5f, p.y}, on_(rest), text, k, alpha);
        };
        const auto fit = [&](std::string_view text, bool big) {
            const float room = c.size.x - 6.f * f;
            if (big && look::width(letter, text) <= room) return write(letter, mid, text, ink);
            const float full = look::width(name, text);
            write(full <= room ? name : look::title(l, 12.5f * k * l.grown * place_.textMul() * room / full), mid, text, ink);
        };
        if (c.key <= Right) {
            if (faces_ == 0) fit(texts[c.key], true);
            else if (faces_ == 1) arrow(d, mid, std::round(7.f * f), c.key, look::fade(on_(ink), alpha));
        } else if (c.key == MouseLeft || c.key == MouseRight) {
            const bool second = c.key == MouseRight, both = buttons_ && cps_;
            const std::string clicks = cps_ ? std::to_string(sample ? (second ? 8 : 12) : input::clicksPerSecond(second)) : std::string{};
            const float part = both ? std::round(c.size.y * (layout_ == 1 ? 0.16f : 0.19f)) : 0.f;
            if (buttons_) write(name, {mid.x, mid.y - part}, second ? "RMB" : "LMB", ink);
            if (cps_) write(count, {mid.x, mid.y + part}, both ? clicks + " CPS" : clicks, both ? soft : ink);
        } else if (c.key == Jump) {
            const ImVec2 half{std::round(c.size.x * 0.18f), std::max(1.f, std::round(1.25f * k))}, p{std::round(mid.x), std::round(mid.y)};
            d->AddRectFilled(p - half, p + half, look::fade(on_(ink), alpha));
        } else {
            fit(texts[c.key == Sneak ? 4 : 5], false);
        }
    }
}

void Keystrokes::onFrame(ImDrawList* draw) {
    if (!place_.visible()) {
        lit_.fill(0.f);
        return;
    }
    bool playing = input::gameMouse() && !ui::capturing();
    const gamekeys::Keys game = gamekeys::current();
    auto held = [&](const gamekeys::Codes& codes) {
        return playing && std::ranges::any_of(codes, [](int vk) { return vk > 0 && input::liveKey(vk); });
    };
    std::array<bool, Keys> down{held(game.forward), held(game.left), held(game.back), held(game.right),
                                playing && input::liveMouse(0), playing && input::liveMouse(1), held(game.jump)};
    if (moves_) down[Sneak] = held(game.sneak), down[Sprint] = held(game.sprint);
    for (int b = 0; b < 2; ++b) {
        auto n = input::clicksSoFar(b);
        if (playing && n != lastPress_[b]) down[4 + b] = true;
        lastPress_[b] = n;
    }
    float ms = ImGui::GetIO().DeltaTime * 1000.f;
    for (size_t i = 0; i < Keys; i++) {
        float& f = lit_[i];
        const int duration = i == MouseLeft || i == MouseRight ? clickFade_.load() : keyFade_.load();
        f = down[i] ? 1.f : std::max(0.f, f - ms / float(duration));
    }
    float k = place_.scale();
    ImVec2 size = measure(k);
    int from = draw->VtxBuffer.Size;
    paint(draw, place_.at(size, spot()), k, 1.f, false);
    hud::dim(draw, from, place_.opacity);
}

void Keystrokes::drawText() {
    pick("Arrangement", "layout", layouts, layout_);
    std::atomic<int> apart{between()};
    if (number("Gap between the keys", apart, "gap", 0, 20, "%d px", nullptr, &place_)) gap_ = apart.load();
    theme::heading("Colors");
    ink("Pressed keys", "pressed", pressedColors, pressed_, own_);
    ink("Color of the letters", "letters", readout::colors, letters_, letterOwn_);
    pick("What lights up", "lights", lights, lights_);
}

void Keystrokes::drawSettings() {
    theme::heading("Keys");
    flag("Walking keys", walk_, "walk");
    if (walk_) pick(nullptr, "faces", faces, faces_);
    flag("Mouse buttons", mouse_, "mouse");
    if (mouse_) {
        if (flag("LMB and RMB on them", buttons_, "buttons") && !buttons_ && !cps_) cps_ = settings()["cps"] = true;
        if (flag("Clicks per second on them", cps_, "cps") && !cps_ && !buttons_) buttons_ = settings()["buttons"] = true;
    }
    flag("Space bar", space_, "space");
    flag("Sneak and sprint", moves_, "moves");
}

void Keystrokes::drawRare() {
    number("Key fade", keyFade_, "keyFadeMs", 40, 1000, "%d ms", "How long a key stays lit after you let it go.");
    if (mouse_) number("Mouse button fade", clickFade_, "clickFadeMs", 40, 1000, "%d ms");
}

static const i18n::Entry german[] = {
    {"WASD, mouse and space bar.", "WASD, Maus und Leertaste."},
    {"Shows the keys you hold as they are set in Minecraft, and both mouse buttons with your clicks per second.",
     "Zeigt, welche Tasten du hältst, so wie sie in Minecraft eingestellt sind, und beide Maustasten mit deinen Klicks pro Sekunde."},
    {"Keys", "Tasten"},
    {"Arrangement", "Anordnung"},
    {"Like on the keyboard", "Wie auf der Tastatur"},
    {"In one row", "In einer Reihe"},
    {"Walking keys", "Lauftasten"},
    {"Letters", "Buchstaben"},
    {"Arrows", "Pfeile"},
    {"Nothing on them", "Ohne Text"},
    {"Mouse buttons", "Maustasten"},
    {"LMB and RMB on them", "LMB und RMB darauf"},
    {"Clicks per second on them", "Klicks pro Sekunde darauf"},
    {"Space bar", "Leertaste"},
    {"Sneak and sprint", "Schleichen und Sprinten"},
    {"Gap between the keys", "Abstand zwischen den Tasten"},
    {"Pressed keys", "Gedrückte Tasten"},
    {"What lights up", "Was aufleuchtet"},
    {"The whole key", "Die ganze Taste"},
    {"Only the frame", "Nur der Rahmen"},
    {"Color", "Farbe"},
    {"Color of the letters", "Farbe der Buchstaben"},
    {"Key fade", "Nachleuchten der Tasten"},
    {"How long a key stays lit after you let it go.", "Wie lange eine Taste nach dem Loslassen noch leuchtet."},
    {"Mouse button fade", "Nachleuchten der Maustasten"},
    {"Ctrl", "Strg"},
    {"Up", "Hoch"},
    {"Down", "Runter"},
};
static const i18n::Table table(german);
