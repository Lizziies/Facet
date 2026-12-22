#include "KillEffects.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Events.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <iterator>
#include <string>

namespace {

KillEffects* owner = nullptr;
std::atomic<bool> killedOnce{false};

constexpr const char* markers[] = {"Cross", "Sparks", "Both", "None"};
// 0 is the menu's accent; 1 and 2 were the first two colours, so their settings keep their meaning
constexpr theme::Swatch colors[] = {
    {"Accent", 0},      {"White", 0xFFFFFF},  {"Red", 0xFF5555},  {"Pink", 0xFF7EB6},
    {"Gold", 0xFFD27A}, {"Purple", 0xB79CFF}, {"Mint", 0x7FE8C3}, {"Sky", 0x7CC8FF},
};
// the same player's death told twice is one kill
constexpr ULONGLONG repeatMs = 3000;
// the marker, the flash and the burst are over long before the line goes
constexpr float markerFor = 0.6f, flashFor = 0.45f, hitFor = 0.18f, burstFor = 1.1f;
constexpr float pi = 3.14159265f;
// the page's preview loops two hits and a kill
constexpr float previewHits[] = {0.f, 0.3f};
constexpr float previewKill = 0.6f;

void event(const game::Ref& who, int id) {
    if (owner && (id == events::Death || id == events::InstantDeath)) owner->died(who);
}

std::string line(int streak) {
    switch (streak) {
    case 1: return i18n::tr("KILL");
    case 2: return i18n::tr("DOUBLE KILL");
    case 3: return i18n::tr("TRIPLE KILL");
    case 4: return i18n::tr("QUADRA KILL");
    default: return i18n::fmt("{} KILLS", streak);
    }
}

ImU32 withAlpha(ImU32 c, float a) {
    unsigned alpha = unsigned(std::clamp(a, 0.f, 1.f) * float((c >> IM_COL32_A_SHIFT) & 0xFF) + 0.5f);
    return (c & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
}

ImU32 lighter(ImU32 c, float t) {
    auto ch = [&](int shift) {
        int v = int((c >> shift) & 0xFF);
        return unsigned(v + int(float(255 - v) * t)) << shift;
    };
    return ch(IM_COL32_R_SHIFT) | ch(IM_COL32_G_SHIFT) | ch(IM_COL32_B_SHIFT) | (c & IM_COL32_A_MASK);
}

ImU32 shade(float alpha) { return IM_COL32(0, 0, 0, int(150.f * std::clamp(alpha, 0.f, 1.f))); }

float easeOut(float q) { return 1.f - (1.f - q) * (1.f - q) * (1.f - q); }

// the same numbers for the same kill on every frame, 0 to 1
float rnd(uint32_t seed, int i, int salt) {
    uint32_t x = seed ^ (uint32_t(i) * 0x9E3779B9u) ^ (uint32_t(salt) * 0x85EBCA6Bu);
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return float(x >> 8) / float(1u << 24);
}

// the kill sound goes two semitones up per kill of a streak, an octave at most
float climb(int streak) { return std::exp2(float(std::clamp(streak - 1, 0, 6)) / 6.f); }

}

KillEffects::KillEffects()
    : Module("Kill Effects",
             "Shows and plays something when a player you fought dies: a marker on your crosshair, a flash along the "
             "screen's edges, crystal shards, rings or hearts, a line with your streak and a sound of your choice. It "
             "counts as your kill when you hit that player within the last seconds or they stood near a crystal you "
             "hit. Facet only reads the death the server tells the game about; nothing is sent.") {
    present("Kill Effects", "Combat", "kill", "A marker, a burst, your streak and a sound for every kill.");
    owner = this;
    events::onPlayer(event);
    game::onAttack([this](const game::Ref& e) { struck(e); });
    hud::add({this, &place_, [this](float k) { return measure(k); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, alpha, 2, 7, 0.6f); }});
}

KillEffects::~KillEffects() { owner = nullptr; }

bool KillEffects::available() const {
#ifdef FACET_SHOTS
    // screenshot builds show the page outside the game
    return true;
#endif
    return events::found() && game::attackHooked();
}

bool KillEffects::draws() const {
    if (!place_.visible()) return false;
    ULONGLONG now = GetTickCount64(), last = lastShow_.load(std::memory_order_relaxed), hit = lastHit_.load(std::memory_order_relaxed);
    return (last && now - last < ULONGLONG(length_.load()) + 100) || (hit && now - hit < ULONGLONG(hitFor * 1000.f) + 50) ||
           startedAt_ >= 0.0;
}

void KillEffects::onEnable() {
    events::start();
    if (playSound_) sound_.prepare();
    if (hitAudio_) hitSound_.prepare();
}

void KillEffects::readSettings() {
    window_ = std::clamp(setting("window", 10), 3, 30);
    streakGap_ = std::clamp(setting("streakGap", 15), 5, 30);
    marker_ = std::clamp(setting("marker", 0), 0, int(std::size(markers)) - 1);
    markerSize_ = std::clamp(setting("markerSize", 100), 50, 200);
    color_ = std::clamp(setting("color", 0), 0, int(std::size(colors)));
    own_.load(settings(), "colorCustom");
    flash_ = std::clamp(setting("flash", 35), 0, 100);
    shards_ = setting("shards", true);
    rings_ = setting("rings", false);
    hearts_ = setting("hearts", false);
    burstSize_ = std::clamp(setting("burstSize", 100), 50, 200);
    text_ = setting("text", true);
    counter_ = setting("counter", true);
    length_ = std::clamp(setting("length", 1800), 1000, 4000);
    playSound_ = setting("soundOn", true);
    rise_ = setting("rise", true);
    everyHit_ = setting("everyHit", false);
    hitAudio_ = setting("hitSoundOn", false);
    sound_.read(settings());
    hitSound_.read(settings());
    place_.load(settings());
    if (enabled()) onEnable();
}

// game thread
void KillEffects::struck(const game::Ref& e) {
    if (!enabled() || (!everyHit_ && !hitAudio_) || !game::isPlayer(e)) return;
    if (everyHit_) lastHit_ = GetTickCount64();
    if (hitAudio_) hitSound_.play();
}

void KillEffects::died(const game::Ref& who) {
    if (!enabled() || !game::isPlayer(who)) return;
    if (!events::fought(who, unsigned(window_) * 1000u)) return;
    ULONGLONG now = GetTickCount64();
    if (who == victim_ && now - victimAt_ < repeatMs) return;
    victim_ = who;
    victimAt_ = now;
    killed(true);
    if (!killedOnce.exchange(true)) logger::info("kill effects: first kill");
}

// a try keeps a streak of its own, so trying it out never turns the next real kill into a double kill
void KillEffects::killed(bool real) {
    ULONGLONG now = GetTickCount64();
    std::atomic<ULONGLONG>& last = real ? lastKill_ : lastTry_;
    std::atomic<int>& run = real ? streak_ : tryStreak_;
    ULONGLONG before = last.exchange(now);
    int streak = before && now - before < ULONGLONG(streakGap_.load()) * 1000 ? run.load() + 1 : 1;
    run = streak;
    showTotal_ = real ? kills_.fetch_add(1) + 1 : kills_.load() + 1;
    showStreak_ = streak;
    lastShow_ = now;
    shows_.fetch_add(1, std::memory_order_release);
    if (playSound_) sound_.play(rise_ ? climb(streak) : 1.f);
}

ImU32 KillEffects::ink(float alpha) const {
    alpha = std::clamp(alpha, 0.f, 1.f);
    int c = color_;
    if (c >= int(std::size(colors))) return theme::rgba(own_.rgb(), alpha);
    return c ? theme::rgba(colors[size_t(c)].rgb, alpha) : theme::accent(alpha);
}

ImVec2 KillEffects::measure(float k) const {
    float fs = std::round(30.f * k * place_.textMul()), small = std::round(13.f * k * place_.numberMul());
    ImVec2 widest = theme::bold()->CalcTextSizeA(fs, FLT_MAX, 0.f, i18n::tr("QUADRA KILL"));
    float h = fs + std::round(8.f * k) + std::max(1.f, std::round(2.f * k));
    if (counter_) h += std::round(6.f * k) + small;
    return {std::ceil(widest.x + 24.f * k), std::ceil(h)};
}

// centred under the crosshair, a little below the middle of the screen
ImVec2 KillEffects::spot(ImVec2 size) const {
    ImVec2 screen = ImGui::GetIO().DisplaySize;
    return {std::floor((screen.x - size.x) * 0.5f), std::floor(screen.y * 0.58f)};
}

// the streak line with a hard shadow like the game's text, the time left as a line under it and the session's kills
void KillEffects::paint(ImDrawList* d, ImVec2 at, float k, float alpha, int streak, unsigned total, float left) {
    ImVec2 size = measure(k);
    float fs = std::round(30.f * k * place_.textMul()), small = std::round(13.f * k * place_.numberMul()),
          px = std::max(1.f, std::round(2.f * k));
    ImU32 color = ink(alpha), dark = shade(alpha);
    std::string text = line(streak);
    ImVec2 ts = theme::bold()->CalcTextSizeA(fs, FLT_MAX, 0.f, text.c_str());
    float mid = at.x + size.x * 0.5f;
    ImVec2 p{std::floor(mid - ts.x * 0.5f), at.y};
    d->AddText(theme::bold(), fs, {p.x + px, p.y + px}, dark, text.c_str());
    d->AddText(theme::bold(), fs, p, color, text.c_str());
    float y = std::floor(at.y + fs + 6.f * k);
    float half = std::floor(ts.x * 0.5f);
    d->AddRectFilled({mid - half + px, y + px}, {mid + half + px, y + 2.f * px}, dark);
    d->AddRectFilled({mid - half, y}, {mid + half, y + px}, withAlpha(color, 0.3f));
    float run = std::floor(ts.x * std::clamp(left, 0.f, 1.f));
    d->AddRectFilled({mid - half, y}, {mid - half + run, y + px}, color);
    if (!counter_) return;
    std::string count = i18n::fmt("{} this session", total);
    ImVec2 cs = theme::mono()->CalcTextSizeA(small, FLT_MAX, 0.f, count.c_str());
    ImVec2 c{std::floor(mid - cs.x * 0.5f), std::floor(y + px + 6.f * k)};
    d->AddText(theme::mono(), small, {c.x + px * 0.5f, c.y + px * 0.5f}, dark, count.c_str());
    d->AddText(theme::mono(), small, c, theme::rgba(0xFFFFFF, 0.85f * alpha), count.c_str());
}

// with the animations off on the Look page only the flash, the cross and the line show
void KillEffects::scene(ImDrawList* d, ImVec2 a, ImVec2 b, ImVec2 c, float markerK, float burstK, float t, uint32_t seed) {
    bool motion = client::schemeChoice().motion;
    flash(d, a, b, t);
    if (motion) burst(d, c, burstK, t, seed);
    marker(d, c, markerK, t, seed, motion);
}

// four arms of square pixels that open out and fade, or pixels that fly off the crosshair
void KillEffects::marker(ImDrawList* d, ImVec2 c, float k, float t, uint32_t seed, bool motion) {
    int style = marker_;
    if (style == 3 || t < 0.f || t >= markerFor) return;
    float fade = 1.f - std::clamp((t - markerFor * 0.4f) / (markerFor * 0.6f), 0.f, 1.f);
    ImU32 color = ink(fade), dark = IM_COL32(0, 0, 0, int(140.f * fade));
    float px = std::max(1.f, std::round(2.f * k));
    c = {std::floor(c.x), std::floor(c.y)};
    if (style == 0 || style == 2) {
        float open = motion ? 1.f - std::pow(1.f - std::clamp(t / 0.18f, 0.f, 1.f), 3.f) : 1.f;
        int gap = 3 + int(std::round(2.f * open));
        for (int i = 0; i < 4; i++)
            for (int sx = -1; sx <= 1; sx += 2)
                for (int sy = -1; sy <= 1; sy += 2) {
                    ImVec2 p{c.x + sx * (gap + i) * px - (sx < 0 ? px : 0.f), c.y + sy * (gap + i) * px - (sy < 0 ? px : 0.f)};
                    d->AddRectFilled({p.x + px * 0.5f, p.y + px * 0.5f}, {p.x + px * 1.5f, p.y + px * 1.5f}, dark);
                    d->AddRectFilled(p, {p.x + px, p.y + px}, color);
                }
    }
    if (!motion || (style != 1 && style != 2)) return;
    constexpr int count = 14;
    for (int i = 0; i < count; i++) {
        float roll = rnd(seed, i, 7), life = 0.4f + 0.2f * roll;
        if (t > life) continue;
        float angle = 2.f * pi * (float(i) + roll * 0.6f) / float(count), speed = 110.f + 90.f * roll;
        // they slow down as they go, so the burst opens fast and settles
        float go = speed * k * (1.f - std::pow(1.f - t / life, 2.f)) * life * 0.5f;
        ImVec2 q{std::floor(c.x + std::cos(angle) * go), std::floor(c.y + std::sin(angle) * go)};
        d->AddRectFilled(q, {q.x + px, q.y + px}, ink(1.f - t / life));
    }
}

// a small cross of four pixels a side for every hit on a player, gone within a fifth of a second
void KillEffects::hitMarker(ImDrawList* d, ImVec2 c, float k, float t) {
    if (t < 0.f || t >= hitFor) return;
    float a = 1.f - t / hitFor, px = std::max(1.f, std::round(2.f * k));
    ImU32 color = ink(a), dark = IM_COL32(0, 0, 0, int(140.f * a));
    c = {std::floor(c.x), std::floor(c.y)};
    for (int i = 0; i < 2; i++)
        for (int sx = -1; sx <= 1; sx += 2)
            for (int sy = -1; sy <= 1; sy += 2) {
                ImVec2 p{c.x + sx * (3 + i) * px - (sx < 0 ? px : 0.f), c.y + sy * (3 + i) * px - (sy < 0 ? px : 0.f)};
                d->AddRectFilled({p.x + px * 0.5f, p.y + px * 0.5f}, {p.x + px * 1.5f, p.y + px * 1.5f}, dark);
                d->AddRectFilled(p, {p.x + px, p.y + px}, color);
            }
}

// a soft band of the colour along every edge, gone within half a second
void KillEffects::flash(ImDrawList* d, ImVec2 a, ImVec2 b, float t) {
    if (flash_ <= 0 || t < 0.f || t >= flashFor) return;
    float alpha = flash_ / 100.f * std::pow(1.f - t / flashFor, 2.f);
    ImU32 on = ink(alpha), off = withAlpha(on, 0.f);
    float w = std::round(std::min(b.x - a.x, b.y - a.y) * 0.09f);
    d->AddRectFilledMultiColor(a, {b.x, a.y + w}, on, on, off, off);
    d->AddRectFilledMultiColor({a.x, b.y - w}, b, off, off, on, on);
    d->AddRectFilledMultiColor(a, {a.x + w, b.y}, on, off, off, on);
    d->AddRectFilledMultiColor({b.x - w, a.y}, b, off, on, on, off);
}

// faceted crystal shards that fly out and fall, diamond rings that open out and pixel hearts that float up; at most
// about 1,500 vertices for a little over a second
void KillEffects::burst(ImDrawList* d, ImVec2 c, float k, float t, uint32_t seed) {
    if (t < 0.f || t >= burstFor) return;
    if (rings_)
        for (int i = 0; i < 2; i++) {
            float q = (t - 0.1f * float(i)) / (0.6f * burstFor);
            if (q < 0.f || q >= 1.f) continue;
            float r = (14.f + 110.f * easeOut(q)) * k, th = std::max(1.f, 3.5f * k * (1.f - q));
            ImVec2 pts[4] = {{c.x, c.y - r}, {c.x + r, c.y}, {c.x, c.y + r}, {c.x - r, c.y}};
            d->AddPolyline(pts, 4, ink((1.f - q) * (i ? 0.55f : 0.9f)), ImDrawFlags_Closed, th);
        }
    if (shards_) {
        constexpr int count = 16;
        for (int i = 0; i < count; i++) {
            float u = rnd(seed, i, 1), v = rnd(seed, i, 2), w = rnd(seed, i, 3);
            float life = 0.9f * burstFor * (0.55f + 0.45f * w);
            if (t >= life) continue;
            float q = t / life, angle = 2.f * pi * (float(i) + 0.6f * u) / float(count);
            float speed = (150.f + 170.f * v) * k;
            float go = 10.f * k + speed * life * 0.5f * (1.f - (1.f - q) * (1.f - q));
            ImVec2 at{c.x + std::cos(angle) * go, c.y + std::sin(angle) * go + 60.f * k * q * q};
            float turn = angle + (w - 0.5f) * 6.f * q;
            ImVec2 ax{std::cos(turn), std::sin(turn)}, side{-ax.y, ax.x};
            float len = (6.f + 6.f * u) * k * (1.f - 0.35f * q), wide = len * 0.42f;
            float alpha = q < 0.7f ? 1.f : (1.f - q) / 0.3f;
            ImVec2 tip{at.x + ax.x * len, at.y + ax.y * len}, tail{at.x - ax.x * len, at.y - ax.y * len};
            d->AddTriangleFilled(tip, {at.x + side.x * wide, at.y + side.y * wide}, tail, ink(alpha));
            d->AddTriangleFilled(tip, tail, {at.x - side.x * wide, at.y - side.y * wide}, lighter(ink(alpha), 0.5f));
        }
    }
    if (hearts_) {
        static constexpr const char* heart[] = {".XX.XX.", "XXXXXXX", "XXXXXXX", ".XXXXX.", "..XXX..", "...X..."};
        constexpr int count = 6;
        for (int i = 0; i < count; i++) {
            float u = rnd(seed, i, 4), v = rnd(seed, i, 5), w = rnd(seed, i, 6);
            float q = (t - w * 0.25f * burstFor) / (0.75f * burstFor);
            if (q < 0.f || q >= 1.f) continue;
            float px = std::max(1.f, std::round(2.f * k * (0.8f + 0.5f * v)));
            float alpha = std::min(q / 0.1f, q < 0.6f ? 1.f : (1.f - q) / 0.4f);
            ImVec2 at{std::floor(c.x + (u - 0.5f) * 90.f * k + std::sin(q * 6.f + u * 6.f) * 6.f * k - 3.5f * px),
                      std::floor(c.y - 16.f * k - 90.f * k * q)};
            // one rect per run of pixels in a row, the shadow one pixel down and right, then three lit pixels
            for (int pass = 0; pass < 2; pass++) {
                float shift = pass ? 0.f : px;
                ImU32 color = pass ? ink(alpha) : shade(alpha);
                for (int row = 0; row < 6; row++)
                    for (int x = 0; x < 7;) {
                        if (heart[row][x] != 'X') {
                            x++;
                            continue;
                        }
                        int end = x;
                        while (end < 7 && heart[row][end] == 'X') end++;
                        d->AddRectFilled({at.x + x * px + shift, at.y + row * px + shift},
                                         {at.x + end * px + shift, at.y + (row + 1) * px + shift}, color);
                        x = end;
                    }
            }
            for (ImVec2 lit : {ImVec2{1.f, 1.f}, ImVec2{2.f, 1.f}, ImVec2{1.f, 2.f}}) {
                ImVec2 p{at.x + lit.x * px, at.y + lit.y * px};
                d->AddRectFilled(p, {p.x + px, p.y + px}, lighter(ink(alpha), 0.6f));
            }
        }
    }
}

void KillEffects::onFrame(ImDrawList* draw) {
    if (draw != ImGui::GetForegroundDrawList() && pageFrame_ >= ImGui::GetFrameCount() - 1) return;
    const bool hidden = draw != ImGui::GetForegroundDrawList() && !place_.visible();
    unsigned shows = shows_.load(std::memory_order_acquire);
    double now = ImGui::GetTime();
    ImVec2 display = ImGui::GetIO().DisplaySize, middle{std::floor(display.x * 0.5f), std::floor(display.y * 0.5f)};
    float mk = ui::scale() * float(markerSize_) / 100.f;
    // the kill's own marker covers the hit that made it
    if (ULONGLONG hit = lastHit_.load(std::memory_order_relaxed); hit && !hidden && startedAt_ < 0.0 && shows == seen_)
        hitMarker(draw, middle, mk, float(GetTickCount64() - hit) / 1000.f);
    if (shows != seen_) {
        seen_ = shows;
        startedAt_ = now;
        shownStreak_ = std::max(1, showStreak_.load());
        shownTotal_ = showTotal_.load();
        seed_ = seed_ * 1664525u + 1013904223u;
    }
    if (startedAt_ < 0.0) return;
    // ImGui's clock stands still while nothing is drawn, so a kill behind one of the game's screens would play late
    const double ago = double(GetTickCount64() - lastShow_.load(std::memory_order_relaxed)) / 1000.0;
    if (ago - (now - startedAt_) > 0.1) startedAt_ = now - ago;
    float t = float(now - startedAt_), shown = float(length_) / 1000.f;
    if (t >= shown) {
        startedAt_ = -1.0;
        return;
    }
    if (hidden) return;
    scene(draw, {0.f, 0.f}, display, middle, mk, ui::scale() * float(burstSize_) / 100.f, t, seed_);
    if (!text_ || hud::editing()) return;
    bool motion = client::schemeChoice().motion;
    float k = place_.scale();
    // with the animations on it drops in a little larger and settles, then fades in its last 0.4 s
    float in = motion ? 1.f - std::pow(1.f - std::clamp(t / 0.14f, 0.f, 1.f), 3.f) : 1.f;
    float out = std::clamp((shown - t) / 0.4f, 0.f, 1.f);
    float grow = motion ? 1.f + 0.18f * (1.f - in) : 1.f;
    ImVec2 size = measure(k * grow);
    ImVec2 base = measure(k);
    ImVec2 at = place_.at(base, spot(base));
    at = {std::floor(at.x - (size.x - base.x) * 0.5f), std::floor(at.y - (size.y - base.y) * 0.5f)};
    int from = draw->VtxBuffer.Size;
    paint(draw, at, k * grow, std::min(in, out), shownStreak_, shownTotal_, 1.f - t / shown);
    hud::dim(draw, from, place_.opacity);
}

// the menu covers the middle of the screen, so the page plays two hits and a kill over and over in a box of its own,
// the streak going from one to three
void KillEffects::preview() {
    float sc = ui::scale(), width = std::floor(ImGui::GetContentRegionAvail().x), height = std::round(190.f * sc);
    ImVec2 a = ImGui::GetCursorScreenPos();
    a = {std::floor(a.x), std::floor(a.y)};
    ImVec2 b{a.x + width, a.y + height};
    ImGui::Dummy({width, height});
    double now = ImGui::GetTime();
    double loop = std::max(2.4, double(previewKill) + double(length_) / 1000.0 + 0.5);
    double t = previewFrom_ < 0.0 ? loop : now - previewFrom_;
    if (t >= loop) {
        previewFrom_ = now;
        previewStreak_ = previewStreak_ % 3 + 1;
        t = 0.0;
    }
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImU32 sky = IM_COL32(44, 52, 74, 255), ground = IM_COL32(18, 20, 27, 255);
    d->AddRectFilled(a, b, ground);
    d->AddRectFilledMultiColor(a, {b.x, a.y + height * 0.55f}, sky, sky, ground, ground);
    d->PushClipRect(a, b, true);
    ImVec2 c{std::floor((a.x + b.x) * 0.5f), std::floor(a.y + height * 0.4f)};
    float px = std::max(1.f, std::round(sc));
    d->AddRectFilled({c.x - 5.f * px, c.y - px * 0.5f}, {c.x + 5.f * px, c.y + px * 0.5f}, IM_COL32(255, 255, 255, 200));
    d->AddRectFilled({c.x - px * 0.5f, c.y - 5.f * px}, {c.x + px * 0.5f, c.y + 5.f * px}, IM_COL32(255, 255, 255, 200));
    float mk = sc * 0.9f * float(markerSize_) / 100.f, sinceKill = float(t) - previewKill;
    if (sinceKill < 0.f && everyHit_) {
        float lastHit = previewHits[0];
        for (float h : previewHits)
            if (float(t) >= h) lastHit = h;
        hitMarker(d, c, mk, float(t) - lastHit);
    }
    scene(d, a, b, c, mk, sc * 0.8f * float(burstSize_) / 100.f, sinceKill, 0x51ED270Bu * uint32_t(previewStreak_));
    float shown = float(length_) / 1000.f;
    if (text_ && sinceKill >= 0.f && sinceKill < shown) {
        bool motion = client::schemeChoice().motion;
        float in = motion ? 1.f - std::pow(1.f - std::clamp(sinceKill / 0.14f, 0.f, 1.f), 3.f) : 1.f;
        float out = std::clamp((shown - sinceKill) / 0.4f, 0.f, 1.f);
        float k = sc * 0.7f * float(place_.size) / 100.f;
        ImVec2 box = measure(k);
        int from = d->VtxBuffer.Size;
        paint(d, {std::floor(c.x - box.x * 0.5f), std::floor(c.y + 30.f * sc)}, k, std::min(in, out), previewStreak_,
              kills_.load() + unsigned(previewStreak_), 1.f - sinceKill / shown);
        hud::dim(d, from, place_.opacity);
    }
    d->PopClipRect();
    d->AddRect(a, b, theme::line(1.f));
}

void KillEffects::drawSettings() {
    auto toggle = [&](const char* label, std::atomic<bool>& v, const char* key) {
        bool on = v;
        if (!theme::toggleRow(label, on)) return false;
        v = !on;
        settings()[key] = !on;
        saved();
        return true;
    };
    auto number = [&](const char* label, std::atomic<int>& v, const char* key, int min, int max, const char* format) {
        int value = v;
        if (!theme::slider(label, &value, min, max, format)) return;
        v = value;
        settings()[key] = value;
        saved();
    };
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 row = ImGui::GetCursorScreenPos();
    ImVec2 box = theme::buttonSize(i18n::tr("Try it"));
    theme::rowLabel(i18n::fmt("Kills this session: {}", kills_.load()).c_str(), box.y);
    ImGui::SetCursorScreenPos({row.x + width - box.x - 1.f, row.y});
    if (theme::button("Try it")) sample();
    // in front of the menu's darkened backdrop, and for a module that is off, which gets no frames of its own
    pageFrame_ = ImGui::GetFrameCount();
    onFrame(ImGui::GetForegroundDrawList());
    preview();
    theme::hint("The box plays two hits and a kill with your settings. Try it shows a kill on the whole screen and "
                "plays its sound; twice in a row makes a double kill. Tries are not counted.");

    theme::heading("Counts as your kill");
    number("Hit within", window_, "window", 3, 30, i18n::tr("%d s"));
    theme::hint("A player you hit within these seconds before they die, or who stood near a crystal you hit in the "
                "last 5 seconds. Servers that never let a player really die (straight back to spawn or into "
                "spectator) tell the game no death, so nothing shows there.");
    number("Streak within", streakGap_, "streakGap", 5, 30, i18n::tr("%d s"));

    theme::heading("Marker");
    int marker = marker_;
    if (theme::chips("marker", markers, marker)) {
        marker_ = marker;
        settings()["marker"] = marker;
        saved();
    }
    if (marker_ != 3) number("Marker size", markerSize_, "markerSize", 50, 200, "%d %%");
    toggle("A small marker on every hit", everyHit_, "everyHit");
    int strength = flash_;
    if (theme::slider("Edge flash", &strength, 0, 100, i18n::tr(strength ? "%d %%" : "Off"))) {
        flash_ = strength;
        settings()["flash"] = strength;
        saved();
    }

    theme::heading("Colour");
    // the accent's swatch shows this frame's accent
    theme::Swatch shown[std::size(colors)];
    std::copy(std::begin(colors), std::end(colors), shown);
    ImU32 accent = theme::accent(1.f);
    shown[0].rgb = ((accent >> IM_COL32_R_SHIFT) & 0xFF) << 16 | ((accent >> IM_COL32_G_SHIFT) & 0xFF) << 8 |
                   ((accent >> IM_COL32_B_SHIFT) & 0xFF);
    int color = color_;
    if (theme::ownSwatches("color", shown, color, own_)) {
        color_ = color;
        settings()["color"] = color;
        if (color == int(std::size(colors))) own_.store(settings(), "colorCustom");
        saved();
    }
    theme::hint(color_ ? "Marker, flash, burst and line take this colour."
                       : "Marker, flash, burst and line take the menu's accent colour.");

    theme::heading("Burst");
    toggle("Crystal shards", shards_, "shards");
    toggle("Rings", rings_, "rings");
    toggle("Hearts", hearts_, "hearts");
    if (shards_ || rings_ || hearts_) number("Burst size", burstSize_, "burstSize", 50, 200, "%d %%");
    if (!client::schemeChoice().motion)
        theme::hint("Animations are off on the Look page, so the burst and the sparks rest; the flash, the cross and the "
                    "line still show.");

    theme::heading("Line");
    toggle("Streak line", text_, "text");
    if (text_) {
        toggle("Kills this session under it", counter_, "counter");
        float seconds = float(length_) / 1000.f;
        if (theme::sliderf("Shown for", &seconds, 1.f, 4.f, 0.1f, 1.8f, i18n::tr("%.1f s"))) {
            length_ = int(std::lround(seconds * 10.f)) * 100;
            settings()["length"] = length_.load();
            saved();
        }
        hud::settings(place_);
    }

    theme::heading("Kill sound");
    toggle("Play a sound", playSound_, "soundOn");
    if (playSound_) {
        toggle("Higher with each kill in a streak", rise_, "rise");
        // nothing on screen changes with the sound's sliders, so the menu stays solid while one moves
        theme::holdSolid();
        if (sound_.draw(settings())) saved();
    }

    theme::heading("Hit sound");
    if (toggle("A sound on every hit on a player", hitAudio_, "hitSoundOn") && hitAudio_) hitSound_.prepare();
    if (hitAudio_) {
        theme::holdSolid();
        if (hitSound_.draw(settings())) saved();
    }
}

static const i18n::Entry german[] = {
    {"A marker, a burst, your streak and a sound for every kill.",
     "Ein Marker, ein Effekt, deine Serie und ein Ton für jeden Kill."},
    {"Shows and plays something when a player you fought dies: a marker on your crosshair, a flash along the "
     "screen's edges, crystal shards, rings or hearts, a line with your streak and a sound of your choice. It "
     "counts as your kill when you hit that player within the last seconds or they stood near a crystal you "
     "hit. Facet only reads the death the server tells the game about; nothing is sent.",
     "Zeigt und spielt etwas, wenn ein Spieler stirbt, mit dem du gekämpft hast: einen Marker am Fadenkreuz, ein "
     "Aufblitzen an den Bildschirmrändern, Kristallsplitter, Ringe oder Herzen, eine Zeile mit deiner Serie und einen "
     "Ton deiner Wahl. Es zählt als dein Kill, wenn du den Spieler in den letzten Sekunden getroffen hast oder er nah "
     "an einem Kristall stand, den du geschlagen hast. Facet liest nur den Tod, den der Server dem Spiel meldet; "
     "gesendet wird nichts."},
    {"KILL", "KILL"},
    {"DOUBLE KILL", "DOPPEL-KILL"},
    {"TRIPLE KILL", "DREIFACH-KILL"},
    {"QUADRA KILL", "VIERFACH-KILL"},
    {"{} KILLS", "{} KILLS"},
    {"{} this session", "{} in dieser Sitzung"},
    {"Kills this session: {}", "Kills in dieser Sitzung: {}"},
    {"Try it", "Ausprobieren"},
    {"The box plays two hits and a kill with your settings. Try it shows a kill on the whole screen and "
     "plays its sound; twice in a row makes a double kill. Tries are not counted.",
     "Die Vorschau spielt zwei Treffer und einen Kill mit deinen Einstellungen. Ausprobieren zeigt einen Kill auf dem "
     "ganzen Bildschirm und spielt seinen Ton; zweimal hintereinander gibt einen Doppel-Kill. Versuche zählen nicht."},
    {"Counts as your kill", "Zählt als dein Kill"},
    {"Hit within", "Treffer innerhalb"},
    {"%d s", "%d s"},
    {"%.1f s", "%.1f s"},
    {"A player you hit within these seconds before they die, or who stood near a crystal you hit in the "
     "last 5 seconds. Servers that never let a player really die (straight back to spawn or into "
     "spectator) tell the game no death, so nothing shows there.",
     "Ein Spieler, den du in diesen Sekunden vor seinem Tod getroffen hast, oder der nah an einem Kristall stand, den "
     "du in den letzten 5 Sekunden geschlagen hast. Server, auf denen niemand wirklich stirbt (direkt zurück zum "
     "Spawn oder in den Zuschauermodus), melden dem Spiel keinen Tod, dort zeigt sich also nichts."},
    {"Streak within", "Serie innerhalb"},
    {"Marker", "Marker"},
    {"Cross", "Kreuz"},
    {"Sparks", "Funken"},
    {"Both", "Beides"},
    {"None", "Keiner"},
    {"Marker size", "Marker-Größe"},
    {"A small marker on every hit", "Ein kleiner Marker bei jedem Treffer"},
    {"Edge flash", "Rand-Blitz"},
    {"Off", "Aus"},
    {"Colour", "Farbe"},
    {"Accent", "Akzent"},
    {"White", "Weiß"},
    {"Red", "Rot"},
    {"Pink", "Rosa"},
    {"Gold", "Gold"},
    {"Purple", "Lila"},
    {"Mint", "Mint"},
    {"Sky", "Himmelblau"},
    {"Marker, flash, burst and line take this colour.", "Marker, Blitz, Effekt und Zeile nehmen diese Farbe."},
    {"Marker, flash, burst and line take the menu's accent colour.",
     "Marker, Blitz, Effekt und Zeile nehmen die Akzentfarbe des Menüs."},
    {"Burst", "Effekt"},
    {"Crystal shards", "Kristallsplitter"},
    {"Rings", "Ringe"},
    {"Hearts", "Herzen"},
    {"Burst size", "Effekt-Größe"},
    {"Animations are off on the Look page, so the burst and the sparks rest; the flash, the cross and the "
     "line still show.",
     "Die Animationen sind auf der Seite Aussehen aus, deshalb ruhen Effekt und Funken; Blitz, Kreuz und Zeile zeigen sich "
     "weiterhin."},
    {"Line", "Zeile"},
    {"Streak line", "Serien-Zeile"},
    {"Kills this session under it", "Kills dieser Sitzung darunter"},
    {"Shown for", "Sichtbar für"},
    {"Kill sound", "Kill-Ton"},
    {"Play a sound", "Einen Ton spielen"},
    {"Higher with each kill in a streak", "Höher mit jedem Kill einer Serie"},
    {"Hit sound", "Treffer-Ton"},
    {"A sound on every hit on a player", "Ein Ton bei jedem Treffer auf einen Spieler"},
};
static const i18n::Table table(german);
