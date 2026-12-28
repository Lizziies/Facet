#include "AntiGhosting.hpp"
#include "Saturation.hpp"
#include "Scene.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "hook/Echo.hpp"
#include "hook/Input.hpp"
#include "hook/PostFx.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <ctime>
#include <iterator>
#include <string>

namespace {

int refreshRate(HWND window) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &info)) return 0;
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (!EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode)) return 0;
    return mode.dmDisplayFrequency > 1 ? int(mode.dmDisplayFrequency) : 0;
}

using Tone = std::array<float, 3>;

struct Ground {
    const char* name;
    Tone under, bars[2];
};

constexpr Ground grounds[] = {
    {"Light and dark", {0.38f, 0.38f, 0.38f}, {{0.74f, 0.74f, 0.74f}, {0.13f, 0.13f, 0.13f}}},
    {"Cave", {0.07f, 0.07f, 0.08f}, {{0.21f, 0.20f, 0.20f}, {0.01f, 0.01f, 0.01f}}},
    {"World colors", {0.45f, 0.62f, 0.33f}, {{0.47f, 0.65f, 1.f}, {0.72f, 0.20f, 0.17f}}},
};
constexpr int brightClicks = 3, clicks = 5;
constexpr double speed = 960.0;
constexpr long long waitFor = 3600;

ImU32 shade(const Tone& c) {
    auto part = [&](int i) { return int(std::lround(std::clamp(c[size_t(i)], 0.f, 1.f) * 255.f)); };
    return IM_COL32(part(0), part(1), part(2), 255);
}

float half(float v) { return std::round(v * 2.f) / 2.f; }

}

struct AntiGhosting::Kind {
    const char* name;
    Values values;
};

const AntiGhosting::Kind AntiGhosting::kinds[] = {
    {"IPS or TN", {4.f, 20, 10, 0}},
    {"VA", {11.f, 120, 20, 3}},
    {"OLED", {1.f, 0, 10, 2}},
};

struct AntiGhosting::Preset {
    const char *key, *name, *about;
    Push push;
};

const AntiGhosting::Preset AntiGhosting::presets[] = {
    {"standard", "Standard", "The same short push for everything that changes. A good start for most monitors.", {30, 0}},
    {"measured", "For my monitor", "Fitted to your monitor by what you see on it. Facet reckons along how far every pixel has got and only adds what is missing.", {}},
    {"gentle", "Gentle", "Half the push. For fast monitors, or when edges glow with Standard.", {15, 0}},
    {"strong", "Strong", "A big push for slow monitors with long trails.", {50, 0}},
    {"dark", "Dark places", "Like Standard, with more of it in caves and at night. Against black smearing.", {30, 80}},
    {"own", "My own", "Your own push. Moving a slider below brings you here.", {}},
};

AntiGhosting::AntiGhosting()
    : Module("Anti Ghosting",
             "Shortens the trails your monitor leaves behind moving things. Every pixel that changes gets a short push past its "
             "new color, so the monitor arrives there sooner. The slower the monitor, the more you see of it.") {
    present("Anti Ghosting", "Visual", "blur", "Shorter trails on your monitor.");
    warning_ = "May lower FPS a little on older graphics cards. Costs nothing when off.";
}

AntiGhosting::~AntiGhosting() { postfx::setAntiGhosting(false, {}); }

AntiGhosting::Values AntiGhosting::now() const { return {response_, dark_, sharp_, room_}; }

AntiGhosting::Push AntiGhosting::push() const {
    const int at = profile_;
    return at == Own ? Push{strength_, pushDark_} : presets[at].push;
}

void AntiGhosting::sync() {
    const Values v = now();
    const Push p = push();
    postfx::setAntiGhosting(active(), {profile_ == Measured, float(p.strength) / 100.f, float(p.dark) / 100.f, v.response, float(v.dark) / 100.f,
                                       float(v.sharp) / 100.f, float(v.room) / 100.f, match_});
}

void AntiGhosting::readSettings() {
    strength_ = std::clamp(setting("strength", 30), 5, 100);
    pushDark_ = std::clamp(setting("dark", 0), 0, 100);
    const std::string kept = setting("profile", std::string(settings().contains("strength") ? "own" : "standard"));
    const auto* at = std::find_if(std::begin(presets), std::end(presets), [&](const Preset& p) { return kept == p.key; });
    profile_ = at == std::end(presets) ? int(Standard) : int(at - presets);
    response_ = std::clamp(setting("response", 4.f), 1.f, 30.f);
    dark_ = std::clamp(setting("darkExtra", 20), 0, 250);
    sharp_ = std::clamp(setting("sharp", 10), 0, 60);
    room_ = std::clamp(setting("room", 0), 0, 10);
    match_ = setting("match", true);
    hunt_ = {};
    if (client::inGame() && !guide_.on() && waiting()) guide_.arm();
    sync();
}

void AntiGhosting::onEnable() { sync(); }
void AntiGhosting::onDisable() { postfx::setAntiGhosting(false, {}); }

void AntiGhosting::choose(int profile) {
    guide_.halt();
    profile_ = profile;
    settings()["profile"] = presets[profile].key;
    hunt_ = {};
    found_.reset();
    ground_ = profile == DarkPlaces ? 1 : 0;
    saved();
    sync();
}

void AntiGhosting::put(const Values& v) {
    response_ = v.response;
    dark_ = v.dark;
    sharp_ = v.sharp;
    room_ = v.room;
    save();
}

void AntiGhosting::save() {
    auto& s = settings();
    s["response"] = response_.load();
    s["darkExtra"] = dark_.load();
    s["sharp"] = sharp_.load();
    s["room"] = room_.load();
    s["match"] = match_.load();
    saved();
    sync();
}

void AntiGhosting::work() {
    guide_.work();
    const auto now = GetTickCount64();
    if (now < due_ || (!enabled() && !guiding() && now - shown_ > 1000)) return;
    due_ = now + 2000;
    HWND window = input::window();
    if (const int hz = refreshRate(window ? window : GetForegroundWindow())) {
        hz_ = hz;
        postfx::setRefresh(hz);
    }
}

bool AntiGhosting::guiding() const { return guide_.on() || (guide_.armed() && input::gameMouse() && !ui::greets()); }

bool AntiGhosting::waiting() {
    const auto since = std::time(nullptr) - config::read(config::module(name()), "find", 0LL);
    return since >= 0 && since < waitFor;
}

bool AntiGhosting::fitted() {
    const auto& kept = config::module(name());
    const auto fit = kept.find("fitted");
    return fit != kept.end() && config::read(*fit, "response", 0.f) == response_ && config::read(*fit, "darkExtra", -1) == dark_;
}

void AntiGhosting::start(bool fromMenu) {
    explaining_ = false;
    hunt_ = {};
    if (!client::inGame()) {
        config::module(name())["find"] = (long long)std::time(nullptr);
        return saved();
    }
    guide_.begin({float(sharp_) / 100.f, float(room_) / 100.f, match_, hz_}, fromMenu);
    if (fromMenu) ui::toggleMenu(false);
}

void AntiGhosting::keep(const ghost::Fit& fit) {
    profile_ = Measured;
    settings()["profile"] = presets[Measured].key;
    put({fit.response, int(std::lround(fit.dark * 100.f)), sharp_, room_});
    config::module(name())["fitted"] = {{"response", response_.load()}, {"darkExtra", dark_.load()}};
    saved();
    setEnabled(true);
}

void AntiGhosting::onFrame(ImDrawList* draw) {
    if (!guiding()) return;
    if (guide_.takeArmed() && !guide_.on()) {
        config::module(name()).erase("find");
        saved();
        start(false);
    }
    const bool before = guide_.held();
    if (const auto answer = guide_.frame(draw, hz_); answer.how == GhostGuide::End::found) keep(answer.fit);
    if (!before && guide_.held() && ui::menuOpen()) theme::summon(this);
}

float AntiGhosting::room() const {
    const float own = float(room_) / 100.f;
    if (!match_) return own;
    const Grade worn = Saturation::worn();
    return ghost::room(own, worn.saturation, worn.vibrance, worn.contrast);
}

ghost::Panel AntiGhosting::panel(const Values& v, float age) const {
    return ghost::panel(v.response, 1.f / float(hz_), age, float(v.dark) / 100.f, float(v.sharp) / 100.f);
}

bool AntiGhosting::lane(int index, float tall, const char* name, bool with, const Values& values) {
    const float sc = ui::scale(), width = std::floor(ImGui::GetContentRegionAvail().x), size = std::round(11.f * sc);
    ImVec2 a = ImGui::GetCursorScreenPos();
    a = {std::floor(a.x), std::floor(a.y)};
    const ImVec2 b{a.x + width, a.y + tall};
    ImGui::PushID(index);
    const bool hit = ImGui::InvisibleButton("lane", {width, tall}) && hunt_.on(), hover = ImGui::IsItemHovered() && hunt_.on();
    ImGui::PopID();
    if (!ImGui::IsItemVisible()) return hit;
    scene::everyFrame();

    const Ground& g = grounds[ground_];
    const Grade worn = ground_ == 2 ? Saturation::worn() : Grade{};
    const bool model = profile_ == Measured;
    const float space = with && model ? room() : 0.f, moved = std::round(float(speed) * age_);
    auto seen = [&](const Tone& c) {
        Tone out = worn(c);
        for (float& v : out) v = ghost::roomy(v, space);
        return out;
    };
    const Tone under = seen(g.under);
    const ghost::Panel p = with ? panel(values, age_) : ghost::Panel{};
    const Push nudged = push();
    const float share = postfx::Echo::share(1.0 / hz_, age_) * float(nudged.strength) / 100.f, more = float(nudged.dark) / 100.f;
    const float bar = std::round(width * 0.14f), apart = std::round(width * 0.5f), way = width + bar;

    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(a, b, shade(under));
    d->PushClipRect(a, b, true);
    auto once = [&](float right, const Tone& want, const Tone& from) {
        const float luma = want[0] * 0.2126f + want[1] * 0.7152f + want[2] * 0.0722f;
        const Tone to = postfx::nudge(want, from, luma, share, more);
        d->AddRectFilled({right - std::min(moved, bar), a.y}, {right, b.y}, shade(to));
    };
    auto change = [&](float right, const Tone& want, const Tone& from) {
        if (!model) return once(right, want, from);
        Tone was = from;
        for (float edge = 0.f; edge < bar; edge += moved) {
            const Tone to = ghost::drive(want, was, p);
            for (size_t i = 0; i < 3; i++) was[i] = ghost::settle(want[i], was[i], to[i], p);
            if (to == want) break;
            d->AddRectFilled({right - std::min(edge + moved, bar), a.y}, {right - edge, b.y}, shade(to));
        }
    };
    for (int i = 0; i < int(std::size(g.bars)); i++) {
        const Tone tone = seen(g.bars[i]);
        const float x = a.x - bar + std::round(float(std::fmod(ImGui::GetTime() * speed + double(apart) * i, double(way))));
        d->AddRectFilled({x, a.y}, {x + bar, b.y}, shade(tone));
        if (!with || moved < 1.f) continue;
        change(x + bar, tone, under);
        change(x, under, tone);
    }
    const float plate = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.f, name).x + 12.f * sc;
    d->AddRectFilled(a, {a.x + plate, b.y}, IM_COL32(12, 11, 14, 255));
    d->AddText(ImGui::GetFont(), size, {a.x + 6.f * sc, std::round(a.y + (tall - size) * 0.5f)}, hover || (with && !hunt_.on()) ? theme::accent2(1.f) : theme::text(1.f), name);
    if (hover) d->AddRect(a, b, theme::accent2(1.f), 0.f, 0, std::max(2.f, std::round(2.f * sc)));
    d->PopClipRect();
    return hit;
}

AntiGhosting::Values AntiGhosting::offer(int lane) const {
    Values v = now();
    v.response = hunt_.response;
    v.dark = hunt_.dark;
    if (hunt_.click < brightClicks) v.response = half(std::clamp(hunt_.around * std::pow(hunt_.reach, float(lane - 1)), 1.f, 30.f));
    else v.dark = std::clamp(int(std::lround(hunt_.around + hunt_.reach * float(lane - 1))), 0, 250);
    return v;
}

void AntiGhosting::take(const Values& v) {
    const bool bright = hunt_.click < brightClicks;
    hunt_.around = bright ? v.response : float(v.dark);
    hunt_.reach = bright ? std::sqrt(hunt_.reach) : hunt_.reach * 0.5f;
    hunt_.click++;
    hunt_.response = v.response;
    hunt_.dark = v.dark;
    if (hunt_.click == brightClicks) {
        hunt_.around = 80.f, hunt_.reach = 80.f;
        ground_ = 1;
    }
    if (hunt_.click < clicks) return;
    hunt_ = {};
    put(v);
    config::module(name())["fitted"] = {{"response", v.response}, {"darkExtra", v.dark}};
    saved();
    found_ = v;
}

void AntiGhosting::hunt() {
    const float sc = ui::scale(), tall = std::round(34.f * sc);
    const std::string step = std::string(i18n::tr(hunt_.click < brightClicks ? "Bright pictures" : "Dark pictures")) + ", " + i18n::fmt("click {} of {}", hunt_.click + 1, clicks);
    theme::hint(step.c_str());
    for (int i = 0; i < 3; i++) {
        const Values v = offer(i);
        const std::string name = hunt_.click < brightClicks ? i18n::fmt("{:.1f} ms", v.response) : i18n::fmt("+{} %", v.dark);
        if (lane(i, tall, name.c_str(), true, v)) return take(v);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y + std::max(1.f, std::round(3.f * sc)));
    }
    theme::gap(4.f);
    theme::hint("Follow the bars with your eyes and click the strip where they look cleanest: no trail, and no bright or dark edge. If all look the same, take the top one.");
    if (theme::button("Stop searching")) hunt_ = {}, ground_ = 0;
}

void AntiGhosting::strip() {
    shown_ = GetTickCount64();
    const double at = ImGui::GetTime(), refresh = 1.0 / hz_;
    age_ = float(std::clamp(drawn_ > 0.0 && at > drawn_ ? at - drawn_ : refresh, refresh * 0.25, 0.1));
    drawn_ = at;
    if (hunt_.on()) return hunt();

    const float sc = ui::scale(), tall = std::round(27.f * sc);
    const char* names[] = {grounds[0].name, grounds[1].name, grounds[2].name};
    theme::chips("ground", names, ground_);
    const Values v = now();
    lane(0, tall, i18n::tr("Without"), false, v);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y + std::max(1.f, std::round(sc)));
    lane(1, tall, i18n::tr("With"), true, v);
    theme::hint("Follow the bars with your eyes. The lower ones should leave a shorter trail, without a bright or dark edge running along.");
    if (profile_ != Measured) return;
    if (theme::button("Compare on the strip")) {
        hunt_ = {0, 5.f, 2.2f, v.response, v.dark};
        ground_ = 0;
        found_.reset();
    }
    theme::tooltip("Without the game: five clicks on the cleanest of three strips.");
    if (found_ && (found_->response != v.response || found_->dark != v.dark)) found_.reset();
    if (found_) theme::hint(i18n::fmt(enabled() ? "Found and saved: {:.1f} ms, in the dark {} % slower." : "Found and saved: {:.1f} ms, in the dark {} % slower. Now switch the module on.", v.response, v.dark).c_str());
}

void AntiGhosting::fineTune() {
    if (profile_ != Measured) {
        Push p = push();
        bool changed = theme::slider("Strength", &p.strength, 5, 100, "%d %%", true);
        theme::tooltip("Higher until the trail is gone, lower again once a bright or dark edge runs along.");
        changed |= theme::slider("More in dark places", &p.dark, 0, 100, "+%d %%", true);
        theme::tooltip("Many monitors are slowest where it is dark, in caves and at night. VA panels most of all.");
        if (!changed) return;
        profile_ = Own;
        strength_ = p.strength;
        pushDark_ = p.dark;
        auto& s = settings();
        s["profile"] = presets[Own].key;
        s["strength"] = p.strength;
        s["dark"] = p.dark;
        saved();
        return sync();
    }
    Values v = now();
    int kind = -1;
    const char* names[std::size(kinds)];
    for (int i = 0; i < int(std::size(kinds)); i++) {
        names[i] = kinds[i].name;
        if (kinds[i].values == v) kind = i;
    }
    if (theme::chips("kind", names, kind)) put(v = kinds[kind].values);
    theme::hint("The panel type is in your monitor's data sheet. It is a good start, the test strip finds the rest.");
    bool changed = theme::sliderf("Response time", &v.response, 1.f, 30.f, 0.5f, 4.f, "%.1f ms");
    theme::tooltip("How long a pixel takes for a new color. The number on the box is mostly far too good.");
    changed |= theme::slider("Slower in the dark", &v.dark, 0, 250, "+%d %%", true);
    theme::tooltip("Many monitors are slowest where it is dark, in caves and at night. VA panels most of all.");
    changed |= theme::slider("Sharper in motion", &v.sharp, 0, 60, "%d %%", true);
    theme::tooltip("A little more push on everything that moves. Edges stay crisper while you turn, too much gives them a rim.");
    changed |= theme::slider("Room in black and white", &v.room, 0, 10, "%d %%", true);
    theme::tooltip("A pixel that is already black or white can't be pushed any further. This lifts black a little and lowers white, so there is room. Helps against black smearing.");
    if (changed) put(v);
    const bool match = match_;
    if (theme::toggleRow("Match with Saturation", match)) {
        match_ = !match;
        save();
    }
    theme::tooltip("The richer your colors, the closer they are to the limit. Facet then gives the push more room by itself.");
    if (const float space = room() * 100.f; match_ && Saturation::worn().saturation != 1.f && space > float(room_) + 0.05f)
        theme::hint(i18n::fmt("With your colors that makes {:.1f} % of room.", space).c_str());
}

void AntiGhosting::explain() {
    theme::hint(client::inGame() ? "1. The menu closes and you are back in the game. That is on purpose, leave it closed."
                                 : "1. Go into the game. The search starts by itself as soon as you walk around in a world.");
    theme::hint("2. Run or fly past some blocks for about 10 seconds, best with a torch or the sky in view.");
    theme::hint("3. Then you see one setting on the left and one on the right. Press 1 if the left looks better, 3 for the right, 2 if you see no difference.");
    theme::hint("4. After three to six answers your setting is saved and switched on.");
    theme::gap(2.f);
    theme::hint("Do it where nobody attacks you: 1, 2, 3 and Esc belong to Facet meanwhile. Esc stops it, and until the end your setting stays as it is.");
    if (theme::button("Start searching", true)) start(true);
    ImGui::SameLine();
    if (theme::button("Not now")) explaining_ = false;
    if (reveal_) ImGui::SetScrollFromPosY(ImGui::GetCursorPosY() - ImGui::GetScrollY() + 30.f * ui::scale(), 1.f);
    reveal_ = false;
}

void AntiGhosting::finder() {
    if (guide_.running()) {
        theme::hint("The search is paused while the menu is open. Close the menu and it goes on.");
        if (theme::button("Go on", true)) ui::toggleMenu(false);
        ImGui::SameLine();
        if (theme::button("Stop searching")) guide_.halt();
        return;
    }
    if (!client::inGame() && waiting()) {
        theme::hint("Now go into the game. The search starts by itself as soon as you walk around in a world.");
        if (theme::button("Stop searching")) {
            config::module(name()).erase("find");
            saved();
        }
        return;
    }
    if (explaining_) return explain();
    if (theme::button("Find my setting", true)) explaining_ = reveal_ = true;
    theme::hint(fitted() ? i18n::fmt("Found for your monitor: {:.1f} ms, in the dark {} % slower.", response_.load(), dark_.load()).c_str()
                         : "Half a minute in the game: you walk, compare two pictures a few times, and Facet keeps what looks best on your monitor.");
}

void AntiGhosting::drawSettings() {
    const char *names[profileCount], *about[profileCount];
    for (int i = 0; i < profileCount; i++) names[i] = presets[i].name, about[i] = presets[i].about;
    theme::heading("Profile");
    int picked = profile_;
    if (theme::chips("profile", names, picked)) choose(picked);
    theme::hintOf(about, profile_);
    finder();

    theme::heading("Test strip");
    strip();

    theme::heading("Fine-tune");
    fineTune();

    const theme::Aside more("Good to know");
    theme::hint("First set Overdrive or Response time in your monitor's own menu to the middle step, that costs nothing.");
    theme::hint("The closer your FPS are to the monitor's refresh rate, the better it works. Far below it the push fades by itself.");
    theme::hint("With Vibrant Visuals the trails can come from Minecraft: TAAU upscaling mixes in older pictures, Bilinear does not.");
    theme::hint("Rests while Motion Blur is on. Recordings show the edges too.");
}

static const i18n::Entry german[] = {
    {"Shorter trails on your monitor.", "Kürzere Schlieren am Monitor."},
    {"Shortens the trails your monitor leaves behind moving things. Every pixel that changes gets a short push past its "
     "new color, so the monitor arrives there sooner. The slower the monitor, the more you see of it.",
     "Verkürzt die Schlieren, die dein Monitor hinter allem zieht, was sich bewegt. Jeder Pixel, der sich ändert, bekommt einen "
     "kurzen Schubs über seine neue Farbe hinaus, damit der Monitor schneller dort ankommt. Je langsamer der Monitor, desto mehr siehst du davon."},
    {"Standard", "Standard"},
    {"Gentle", "Sanft"},
    {"Strong", "Kräftig"},
    {"Dark places", "Dunkle Orte"},
    {"For my monitor", "Für meinen Monitor"},
    {"My own", "Eigenes"},
    {"The same short push for everything that changes. A good start for most monitors.",
     "Derselbe kurze Schubs für alles, was sich ändert. Ein guter Anfang für die meisten Monitore."},
    {"Half the push. For fast monitors, or when edges glow with Standard.",
     "Halb so viel Schubs. Für schnelle Monitore, oder wenn mit Standard helle Kanten mitlaufen."},
    {"A big push for slow monitors with long trails.", "Ein kräftiger Schubs für langsame Monitore mit langen Schlieren."},
    {"Like Standard, with more of it in caves and at night. Against black smearing.",
     "Wie Standard, aber mehr davon in Höhlen und nachts. Gegen schwarze Schlieren."},
    {"Fitted to your monitor by what you see on it. Facet reckons along how far every pixel has got and only adds what is missing.",
     "Angepasst an deinen Monitor, nach dem, was du darauf siehst. Facet rechnet mit, wie weit jeder Pixel schon ist, und gibt nur dazu, was fehlt."},
    {"1. The menu closes and you are back in the game. That is on purpose, leave it closed.",
     "1. Das Menü geht zu und du bist wieder im Spiel. Das ist Absicht, lass es zu."},
    {"2. Run or fly past some blocks for about 10 seconds, best with a torch or the sky in view.", "2. Lauf oder flieg rund 10 Sekunden an Blöcken vorbei, am besten auch an einer Fackel oder vor hellem Himmel."},
    {"3. Then you see one setting on the left and one on the right. Press 1 if the left looks better, 3 for the right, 2 if you see no difference.",
     "3. Dann siehst du links die eine und rechts die andere Einstellung. Drück 1, wenn links besser aussieht, 3 für rechts und 2, wenn du keinen Unterschied siehst."},
    {"4. After three to six answers your setting is saved and switched on.",
     "4. Nach drei bis sechs Antworten ist deine Einstellung gespeichert und eingeschaltet."},
    {"Do it where nobody attacks you: 1, 2, 3 and Esc belong to Facet meanwhile. Esc stops it, and until the end your setting stays as it is.",
     "Mach das, wo dich niemand angreift: 1, 2, 3 und Esc gehören solange Facet. Esc beendet die Suche, und bis zum Schluss bleibt deine Einstellung, wie sie ist."},
    {"Start searching", "Suche starten"},
    {"1. Go into the game. The search starts by itself as soon as you walk around in a world.",
     "1. Geh ins Spiel. Die Suche startet von selbst, sobald du in einer Welt herumläufst."},
    {"Not now", "Nicht jetzt"},
    {"Go on", "Weiter"},
    {"The search is paused while the menu is open. Close the menu and it goes on.",
     "Die Suche pausiert, solange das Menü offen ist. Mach das Menü zu, dann geht sie weiter."},
    {"Now go into the game. The search starts by itself as soon as you walk around in a world.",
     "Geh jetzt ins Spiel. Die Suche startet von selbst, sobald du in einer Welt herumläufst."},
    {"Found for your monitor: {:.1f} ms, in the dark {} % slower.", "Für deinen Monitor gefunden: {:.1f} ms, im Dunkeln {} % langsamer."},
    {"Half a minute in the game: you walk, compare two pictures a few times, and Facet keeps what looks best on your monitor.",
     "Eine halbe Minute im Spiel: Du läufst, vergleichst ein paar Mal zwei Bilder, und Facet behält, was auf deinem Monitor am besten aussieht."},
    {"Your own push. Moving a slider below brings you here.", "Dein eigener Schubs. Sobald du unten einen Regler bewegst, landest du hier."},
    {"Strength", "Stärke"},
    {"Higher until the trail is gone, lower again once a bright or dark edge runs along.",
     "Höher, bis die Schliere weg ist, und wieder niedriger, sobald eine helle oder dunkle Kante mitläuft."},
    {"More in dark places", "Mehr im Dunkeln"},
    {"Without", "Ohne"},
    {"With", "Mit"},
    {"Light and dark", "Hell und dunkel"},
    {"Cave", "Höhle"},
    {"World colors", "Farben der Welt"},
    {"Test strip", "Teststreifen"},
    {"Follow the bars with your eyes. The lower ones should leave a shorter trail, without a bright or dark edge running along.",
     "Verfolge die Balken mit den Augen. Die unteren sollen eine kürzere Schliere ziehen, ohne dass eine helle oder dunkle Kante mitläuft."},
    {"Find my setting", "Meine Einstellung finden"},
    {"Compare on the strip", "Am Streifen vergleichen"},
    {"Without the game: five clicks on the cleanest of three strips.", "Ohne das Spiel: fünf Klicks auf den saubersten von drei Streifen."},
    {"Stop searching", "Suche beenden"},
    {"click {} of {}", "Klick {} von {}"},
    {"Found and saved: {:.1f} ms, in the dark {} % slower.", "Gefunden und gespeichert: {:.1f} ms, im Dunkeln {} % langsamer."},
    {"Found and saved: {:.1f} ms, in the dark {} % slower. Now switch the module on.",
     "Gefunden und gespeichert: {:.1f} ms, im Dunkeln {} % langsamer. Jetzt noch das Modul einschalten."},
    {"Bright pictures", "Helle Bilder"},
    {"Dark pictures", "Dunkle Bilder"},
    {"Follow the bars with your eyes and click the strip where they look cleanest: no trail, and no bright or dark edge. If all look the same, take the top one.",
     "Verfolge die Balken mit den Augen und klick auf den Streifen, in dem sie am saubersten aussehen: keine Schliere und keine helle oder dunkle Kante. Sehen alle gleich aus, nimm den obersten."},
    {"IPS or TN", "IPS oder TN"},
    {"The panel type is in your monitor's data sheet. It is a good start, the test strip finds the rest.",
     "Der Panel-Typ steht im Datenblatt deines Monitors. Er ist ein guter Anfang, den Rest findet der Teststreifen."},
    {"Response time", "Reaktionszeit"},
    {"How long a pixel takes for a new color. The number on the box is mostly far too good.",
     "So lange braucht ein Pixel für eine neue Farbe. Die Zahl auf der Packung ist meistens viel zu gut."},
    {"Slower in the dark", "Langsamer im Dunkeln"},
    {"Many monitors are slowest where it is dark, in caves and at night. VA panels most of all.",
     "Viele Monitore sind im Dunkeln am langsamsten, also in Höhlen und nachts. VA-Panels am meisten."},
    {"Sharper in motion", "Schärfer in Bewegung"},
    {"A little more push on everything that moves. Edges stay crisper while you turn, too much gives them a rim.",
     "Etwas mehr Schub für alles, was sich bewegt. Kanten bleiben beim Umsehen schärfer, zu viel gibt ihnen einen Rand."},
    {"Room in black and white", "Platz in Schwarz und Weiß"},
    {"A pixel that is already black or white can't be pushed any further. This lifts black a little and lowers white, so there is room. Helps against black smearing.",
     "Ein Pixel, der schon schwarz oder weiß ist, lässt sich nicht weiter anschieben. Das hebt Schwarz etwas an und senkt Weiß, damit Platz ist. Hilft gegen schwarze Schlieren."},
    {"Match with Saturation", "Mit Saturation abstimmen"},
    {"The richer your colors, the closer they are to the limit. Facet then gives the push more room by itself.",
     "Je kräftiger deine Farben sind, desto näher sind sie am Anschlag. Facet gibt dem Schub dann von selbst mehr Platz."},
    {"With your colors that makes {:.1f} % of room.", "Bei deinen Farben sind das {:.1f} % Platz."},
    {"Good to know", "Gut zu wissen"},
    {"First set Overdrive or Response time in your monitor's own menu to the middle step, that costs nothing.",
     "Stell zuerst im Menü deines Monitors Overdrive oder Reaktionszeit auf die mittlere Stufe, das kostet nichts."},
    {"The closer your FPS are to the monitor's refresh rate, the better it works. Far below it the push fades by itself.",
     "Je näher deine FPS an der Bildrate des Monitors sind, desto besser wirkt es. Weit darunter lässt der Schub von selbst nach."},
    {"With Vibrant Visuals the trails can come from Minecraft: TAAU upscaling mixes in older pictures, Bilinear does not.",
     "Mit Vibrant Visuals können die Schlieren von Minecraft selbst kommen: Die Hochskalierung TAAU mischt ältere Bilder hinein, Bilinear nicht."},
    {"Rests while Motion Blur is on. Recordings show the edges too.", "Ruht, solange Motion Blur an ist. Auf Aufnahmen sieht man die Kanten auch."},
};
static const i18n::Table table(german);
