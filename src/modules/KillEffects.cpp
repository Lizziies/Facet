#include "KillEffects.hpp"
#include "ItemIcons.hpp"
#include "Scene.hpp"
#include "core/Clock.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Equipment.hpp"
#include "game/Events.hpp"
#include "game/Memory.hpp"
#include "game/World.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>

namespace {

KillEffects* owner = nullptr;
std::atomic<bool> killedOnce{false};

constexpr const char* markers[] = {"Cross", "Sparks", "Both", "No marker"};
constexpr const char* saying[] = {"Number", "Words", "Your own"};
constexpr const char* itemsShown[] = {"What you used", "Sword", "End Crystal", "No icon"};
constexpr theme::Swatch colors[] = {
    {"Accent", 0},      {"White", 0xFFFFFF},  {"Red", 0xFF5555},  {"Pink", 0xFF7EB6},
    {"Gold", 0xFFD27A}, {"Purple", 0xB79CFF}, {"Mint", 0x7FE8C3}, {"Sky", 0x7CC8FF},
};
constexpr int lastColor = int(std::size(colors)), mostMarks = 10;
constexpr ULONGLONG repeatMs = 3000, fetchMs = 1000;
constexpr float flashFor = 0.45f, hitFor = 0.18f, burstFor = 1.1f;
constexpr float pi = 3.14159265f;
constexpr float previewHits[] = {0.f, 0.3f};
constexpr float previewKill = 0.6f;

void event(const game::Ref& who, int id) {
    if (owner && (id == events::Death || id == events::InstantDeath)) owner->died(who);
}

bool counts(const game::Ref& e, bool mobs) { return game::isPlayer(e) || (mobs && game::isMob(e)); }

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

float rnd(uint32_t seed, int i, int salt) {
    uint32_t x = seed ^ (uint32_t(i) * 0x9E3779B9u) ^ (uint32_t(salt) * 0x85EBCA6Bu);
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return float(x >> 8) / float(1u << 24);
}

float climb(int streak) { return std::exp2(float(std::clamp(streak - 1, 0, 6)) / 6.f); }

ImU32 swatch(int picked, const theme::Own& own, float alpha) {
    alpha = std::clamp(alpha, 0.f, 1.f);
    if (picked >= lastColor) return theme::rgba(own.rgb(), alpha);
    return picked ? theme::rgba(colors[size_t(picked)].rgb, alpha) : theme::accent(alpha);
}

}

KillEffects::KillEffects()
    : Module("Kill Effects",
             "Marks a kill on your crosshair, counts your streak and plays a sound. A kill counts as yours when you hit "
             "the target, or a crystal next to it, shortly before it died.") {
    present("Kill Effects", "Combat", "kill", "Marker, streak and sound per kill.");
    owner = this;
    events::onPlayer(event);
    events::onMob(event);
    game::onAttack([this](const game::Ref& e) { struck(e); });
    world::onTick([this](uintptr_t player) { tick(player); }, "Kill Effects tick");
    static const Note example{"minecraft:netherite_sword", 2, 7, 0.6f};
    hud::add({this, &place_, [this](float k) { return measure(example, k); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) {
                  Note n = example;
                  n.item = iconFor(n.item);
                  paint(d, at, n, k, alpha);
              }});
}

KillEffects::~KillEffects() { owner = nullptr; }

bool KillEffects::available() const {
#ifdef FACET_SHOTS
    return true;
#endif
    return events::found() && game::attackHooked();
}

float KillEffects::stays() const {
    const float shown = float(length_) / 1000.f;
    return stay_ ? std::max(shown, float(streakGap_)) : shown;
}

bool KillEffects::draws() const {
    const ULONGLONG now = fine::ms(), fetch = fetchFrom_.load(std::memory_order_relaxed);
    if (fetch && now - fetch < fetchMs) return true;
    if (!place_.visible()) return false;
    const ULONGLONG last = lastShow_.load(std::memory_order_relaxed), hit = lastHit_.load(std::memory_order_relaxed);
    return (last && now - last < ULONGLONG(stays() * 1000.f) + 100) || (hit && now - hit < ULONGLONG(hitFor * 1000.f) + 50) || startedAt_ >= 0.0;
}

void KillEffects::onEnable() {
    icons::needIcons(icons::KillEffectsUse, true);
    if (mobs_) events::startMobs();
    else events::start();
    if (playSound_) sound_.prepare();
    if (hitAudio_) hitSound_.prepare();
}

void KillEffects::onDisable() { icons::needIcons(icons::KillEffectsUse, false); }

void KillEffects::readSettings() {
    mobs_ = setting("mobs", true);
    window_ = std::clamp(setting("window", 10), 3, 30);
    streakGap_ = std::clamp(setting("streakGap", 15), 5, 60);
    color_ = std::clamp(setting("color", 0), 0, lastColor);
    own_.load(settings(), "colorCustom");
    text_ = setting("text", true);
    says_ = std::clamp(setting("says", 1), 0, int(std::size(saying)) - 1);
    words_ = setting("words", std::string{});
    icon_ = std::clamp(setting("icon", 0), 0, int(std::size(itemsShown)) - 1);
    marks_ = setting("marks", false);
    timer_ = setting("timer", false);
    counter_ = setting("counter", false);
    stay_ = setting("stay", false);
    length_ = std::clamp(setting("length", 1800), 1000, 4000);
    noteColor_ = std::clamp(setting("noteColor", color_ ? color_.load() : 1), 0, lastColor);
    noteOwn_ = own_;
    noteOwn_.load(settings(), "noteColorCustom");
    marker_ = std::clamp(setting("marker", 0), 0, int(std::size(markers)) - 1);
    markerSize_ = std::clamp(setting("markerSize", 100), 50, 200);
    arms_ = std::clamp(setting("arms", 4), 1, 10);
    reach_ = std::clamp(setting("reach", 5), 1, 14);
    markerMs_ = std::clamp(setting("markerMs", 600), 200, 1500);
    everyHit_ = setting("everyHit", false);
    hitColor_ = std::clamp(setting("hitColor", 0), 0, lastColor);
    hitOwn_ = {};
    hitOwn_.load(settings(), "hitColorCustom");
    flash_ = std::clamp(setting("flash", 0), 0, 100);
    shards_ = setting("shards", false);
    rings_ = setting("rings", false);
    hearts_ = setting("hearts", false);
    burstSize_ = std::clamp(setting("burstSize", 100), 50, 200);
    playSound_ = setting("soundOn", true);
    rise_ = setting("rise", true);
    hitAudio_ = setting("hitSoundOn", false);
    sound_.read(settings());
    hitSound_.read(settings());
    place_.load(settings());
    if (enabled()) onEnable();
}

void KillEffects::tick(uintptr_t player) {
    if (!enabled() || !text_ || icon_ != 0) return;
    const uintptr_t stack = world::carriedItem(player);
    const uintptr_t item = stack ? mem::pointer(mem::pointer(stack + uintptr_t(sigs::cachedOffset<struct KillStackItem>("stack.item", 8)))) : 0;
    if (item == heldItem_) return;
    heldItem_ = item;
    held_ = item ? equip::itemId(item) : std::string{};
}

void KillEffects::struck(const game::Ref& e) {
    if (!enabled()) return;
    const bool living = counts(e, mobs_);
    if (text_ && icon_ == 0 && (living || game::isCrystal(e))) {
        const std::string used = living ? held_ : "minecraft:end_crystal";
        std::scoped_lock g(itemLock_);
        if (!used.empty() && used != fetch_) {
            fetch_ = used;
            fetchFrom_ = fine::ms();
        }
    }
    if (!living) return;
    if (everyHit_) lastHit_ = fine::ms();
    if (hitAudio_) hitSound_.play();
}

void KillEffects::died(const game::Ref& who) {
    if (!enabled() || !counts(who, mobs_)) return;
    const events::How how = events::foughtHow(who, unsigned(window_) * 1000u);
    if (how == events::How::None) return;
    ULONGLONG now = fine::ms();
    if (who == victim_ && now - victimAt_ < repeatMs) return;
    victim_ = who;
    victimAt_ = now;
    killed(true, how == events::How::Crystal ? "minecraft:end_crystal" : held_);
    if (!killedOnce.exchange(true)) logger::info("kill effects: first kill");
}

void KillEffects::killed(bool real, std::string item) {
    ULONGLONG now = fine::ms();
    std::atomic<ULONGLONG>& last = real ? lastKill_ : lastTry_;
    std::atomic<int>& run = real ? streak_ : tryStreak_;
    ULONGLONG before = last.exchange(now);
    int streak = before && now - before < ULONGLONG(streakGap_.load()) * 1000 ? run.load() + 1 : 1;
    run = streak;
    showTotal_ = real ? kills_.fetch_add(1) + 1 : kills_.load() + 1;
    showStreak_ = streak;
    {
        std::scoped_lock g(itemLock_);
        showItem_ = std::move(item);
    }
    lastShow_ = now;
    shows_.fetch_add(1, std::memory_order_release);
    if (playSound_) sound_.play(rise_ ? climb(streak) : 1.f);
}

std::string KillEffects::iconFor(const std::string& used) const {
    switch (icon_) {
    case 0: return used;
    case 1: return "minecraft:netherite_sword";
    case 2: return "minecraft:end_crystal";
    default: return {};
    }
}

std::string KillEffects::text(int streak) const {
    if (says_ == 1) return streak == 1 ? i18n::tr("Kill") : i18n::fmt("{} kills", streak);
    if (says_ == 2 && !words_.empty()) return streak == 1 ? words_ : std::format("{} {}", words_, streak);
    return std::to_string(streak);
}

ImU32 KillEffects::ink(float alpha) const { return swatch(color_, own_, alpha); }

ImU32 KillEffects::hitInk(float alpha) const { return hitColor_ ? swatch(hitColor_, hitOwn_, alpha) : ink(alpha); }

ImU32 KillEffects::noteInk(bool boxed) const { return noteColor_ == 1 ? look::ink(place_.face(), boxed) : look::legible(place_.face(), boxed, swatch(noteColor_, noteOwn_, 1.f)); }

KillEffects::Sizes KillEffects::sizes(float k) const {
    const look::Look& l = place_.face();
    const float room = l.boxAlpha > 0 ? float(l.room) / 100.f : 0.f;
    Sizes z{says_ == 0 ? look::figures(l, 19.f * k * place_.numberMul()) : look::title(l, 17.f * k * place_.textMul()), look::words(l, 12.5f * k * l.grown * place_.textMul())};
    z.padX = std::round(12.f * k * room);
    z.padY = std::round(7.f * k * room);
    z.icon = std::round(22.f * k);
    z.gap = std::round(8.f * k);
    z.mark = std::round(8.f * k);
    z.high = std::max(z.main.base - z.main.top, icon_ == 3 ? 0.f : z.icon);
    return z;
}

ImVec2 KillEffects::measure(const Note& n, float k) const {
    const Sizes z = sizes(k);
    float w = look::width(z.main, text(n.streak));
    if (icons::byId(iconFor(n.item))) w += z.icon + z.gap;
    if (marks_) w += z.gap + float(std::min(n.streak, mostMarks)) * (z.mark + std::round(3.f * k)) - std::round(3.f * k);
    if (counter_) w += z.gap * 1.5f + look::width(z.side, i18n::fmt("{} this session", n.total));
    const float under = timer_ ? std::round(7.f * k) : 0.f;
    return {std::ceil(w + z.padX * 2.f), std::ceil(z.high + z.padY * 2.f + under)};
}

ImVec2 KillEffects::spot(ImVec2 size) const {
    ImVec2 screen = ImGui::GetIO().DisplaySize;
    return {std::floor((screen.x - size.x) * 0.5f), std::floor(screen.y * 0.58f)};
}

void KillEffects::paint(ImDrawList* d, ImVec2 at, const Note& n, float k, float alpha) const {
    const look::Look& l = place_.face();
    const Sizes z = sizes(k);
    const ImVec2 size = measure(n, k);
    const bool boxed = l.boxAlpha > 0;
    if (boxed) look::box(d, l, {at, at + size}, k, alpha);
    const float mid = std::round(at.y + z.padY + z.high * 0.5f);
    float x = std::round(at.x + z.padX);
    if (const std::string item = iconFor(n.item); icons::byId(item)) {
        icons::drawById(d, item, {x, std::round(mid - z.icon * 0.5f)}, z.icon, alpha);
        x += z.icon + z.gap;
    }
    const std::string line = text(n.streak);
    look::put(d, l, z.main, {x, mid}, noteInk(boxed), line, k, alpha);
    x += look::width(z.main, line);
    if (marks_) {
        x += z.gap;
        for (int i = 0; i < std::min(n.streak, mostMarks); i++) {
            const ImVec2 a{x, std::round(mid - z.mark * 0.5f)};
            look::shape(d, l, a, a + ImVec2{z.mark, z.mark}, theme::accent(alpha), k, 0.4f);
            x += z.mark + std::round(3.f * k);
        }
        x -= std::round(3.f * k);
    }
    if (counter_) look::put(d, l, z.side, {x + z.gap * 1.5f, mid}, look::names(l, boxed), i18n::fmt("{} this session", n.total), k, alpha);
    if (!timer_) return;
    const float high = std::max(2.f, std::round(3.f * k)), low = at.y + size.y - std::max(z.padY * 0.7f, high) - high;
    look::meter(d, l, {at.x + z.padX, std::round(low)}, {at.x + size.x - z.padX, std::round(low) + high}, n.left, theme::accent(1.f), alpha);
}

void KillEffects::scene(ImDrawList* d, ImVec2 a, ImVec2 b, ImVec2 c, float markerK, float burstK, float t, uint32_t seed) {
    bool motion = client::schemeChoice().motion;
    flash(d, a, b, t);
    if (motion) burst(d, c, burstK, t, seed);
    marker(d, c, markerK, t, seed, motion);
}

void KillEffects::cross(ImDrawList* d, ImVec2 c, float px, int gap, int arms, ImU32 color, ImU32 dark) const {
    c = {std::floor(c.x), std::floor(c.y)};
    for (int i = 0; i < arms; i++)
        for (int sx = -1; sx <= 1; sx += 2)
            for (int sy = -1; sy <= 1; sy += 2) {
                const ImVec2 p{c.x + sx * (gap + i) * px - (sx < 0 ? px : 0.f), c.y + sy * (gap + i) * px - (sy < 0 ? px : 0.f)};
                d->AddRectFilled({p.x + px * 0.5f, p.y + px * 0.5f}, {p.x + px * 1.5f, p.y + px * 1.5f}, dark);
                d->AddRectFilled(p, {p.x + px, p.y + px}, color);
            }
}

void KillEffects::marker(ImDrawList* d, ImVec2 c, float k, float t, uint32_t seed, bool motion) {
    const int style = marker_;
    const float lasts = float(markerMs_) / 1000.f;
    if (style == 3 || t < 0.f || t >= lasts) return;
    const float fade = 1.f - std::clamp((t - lasts * 0.4f) / (lasts * 0.6f), 0.f, 1.f), px = std::max(1.f, std::round(2.f * k));
    if (style == 0 || style == 2) {
        const float open = motion ? easeOut(std::clamp(t / 0.18f, 0.f, 1.f)) : 1.f;
        cross(d, c, px, std::max(1, reach_ - 2 + int(std::round(2.f * open))), arms_, ink(fade), IM_COL32(0, 0, 0, int(140.f * fade)));
    }
    if (!motion || (style != 1 && style != 2)) return;
    constexpr int count = 14;
    for (int i = 0; i < count; i++) {
        const float roll = rnd(seed, i, 7), life = lasts * (0.67f + 0.33f * roll);
        if (t > life) continue;
        const float angle = 2.f * pi * (float(i) + roll * 0.6f) / float(count), speed = 110.f + 90.f * roll;
        const float go = speed * k * (1.f - std::pow(1.f - t / life, 2.f)) * life * 0.5f;
        const ImVec2 q{std::floor(c.x + std::cos(angle) * go), std::floor(c.y + std::sin(angle) * go)};
        d->AddRectFilled(q, {q.x + px, q.y + px}, ink(1.f - t / life));
    }
}

void KillEffects::hitMarker(ImDrawList* d, ImVec2 c, float k, float t) {
    if (t < 0.f || t >= hitFor) return;
    const float a = 1.f - t / hitFor;
    cross(d, c, std::max(1.f, std::round(2.f * k)), std::max(1, reach_ - 2), std::max(1, arms_ / 2), hitInk(a), IM_COL32(0, 0, 0, int(140.f * a)));
}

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
        constexpr int count = 18;
        const float unit = std::max(1.f, std::round(2.f * k));
        for (int i = 0; i < count; i++) {
            const float u = rnd(seed, i, 1), v = rnd(seed, i, 2), w = rnd(seed, i, 3), life = burstFor * (0.45f + 0.45f * w);
            if (t >= life) continue;
            const float q = t / life, angle = 2.f * pi * (float(i) + 0.6f * u) / float(count);
            const float go = (10.f + (150.f + 170.f * v) * life * 0.5f * (1.f - (1.f - q) * (1.f - q))) * k;
            const ImVec2 p{std::floor(c.x + std::cos(angle) * go), std::floor(c.y + std::sin(angle) * go + 110.f * k * q * q)};
            const float alpha = q < 0.7f ? 1.f : (1.f - q) / 0.3f, wide = unit * (u > 0.5f ? 3.f : 2.f), tall = unit * (v > 0.5f ? 3.f : 2.f);
            d->AddRectFilled({p.x + unit * 0.5f, p.y + unit * 0.5f}, {p.x + wide + unit * 0.5f, p.y + tall + unit * 0.5f}, shade(alpha));
            d->AddRectFilled(p, {p.x + wide, p.y + tall}, ink(alpha));
            d->AddRectFilled(p, {p.x + unit, p.y + unit}, lighter(ink(alpha), 0.55f));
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
    if (const ULONGLONG from = fetchFrom_.load(std::memory_order_relaxed)) {
        std::string id;
        {
            std::scoped_lock g(itemLock_);
            id = fetch_;
        }
        if (icons::byId(id) || fine::ms() - from >= fetchMs) fetchFrom_ = 0;
    }
    if (draw != ImGui::GetForegroundDrawList() && pageFrame_ >= ImGui::GetFrameCount() - 1) return;
    const bool hidden = draw != ImGui::GetForegroundDrawList() && !place_.visible();
    unsigned shows = shows_.load(std::memory_order_acquire);
    double now = ImGui::GetTime();
    ImVec2 display = ImGui::GetIO().DisplaySize, middle{std::floor(display.x * 0.5f), std::floor(display.y * 0.5f)};
    float mk = ui::scale() * float(markerSize_) / 100.f;
    const bool marking = startedAt_ >= 0.0 && now - startedAt_ < double(markerMs_) / 1000.0;
    if (ULONGLONG hit = lastHit_.load(std::memory_order_relaxed); hit && !hidden && !marking && shows == seen_)
        hitMarker(draw, middle, mk, float(fine::ms() - hit) / 1000.f);
    if (shows != seen_) {
        const bool again = startedAt_ >= 0.0 && now - startedAt_ < stays();
        seen_ = shows;
        startedAt_ = now;
        risen_ = again;
        shown_.streak = std::max(1, showStreak_.load());
        shown_.total = showTotal_.load();
        std::scoped_lock g(itemLock_);
        shown_.item = showItem_;
        seed_ = seed_ * 1664525u + 1013904223u;
    }
    if (startedAt_ < 0.0) return;
    const double ago = double(fine::ms() - lastShow_.load(std::memory_order_relaxed)) / 1000.0;
    if (ago - (now - startedAt_) > 0.1) startedAt_ = now - ago;
    const float t = float(now - startedAt_), shown = stays();
    if (t >= shown) {
        startedAt_ = -1.0;
        return;
    }
    if (hidden) return;
    scene(draw, {0.f, 0.f}, display, middle, mk, ui::scale() * float(burstSize_) / 100.f, t, seed_);
    if (!text_ || hud::editing()) return;
    shown_.left = 1.f - t / float(streakGap_);
    const float k = place_.scale(), in = client::schemeChoice().motion && !risen_ ? easeOut(std::clamp(t / 0.14f, 0.f, 1.f)) : 1.f;
    const ImVec2 size = measure(shown_, k);
    ImVec2 at = place_.at(size, spot(size));
    at.y += std::round((1.f - in) * 6.f * k);
    const int from = draw->VtxBuffer.Size;
    paint(draw, at, shown_, k, std::min(in, std::clamp((shown - t) / 0.3f, 0.f, 1.f)));
    hud::dim(draw, from, place_.opacity);
}

void KillEffects::preview() {
    const auto [d, a, b, unit, seen, held, clicked] = ::scene::canvas(0.42f);
    const float shown = float(length_) / 1000.f;
    const double now = ImGui::GetTime(), loop = std::max(2.4, double(previewKill + shown) + 0.5);
    double t = previewFrom_ < 0.0 ? loop : now - previewFrom_;
    if (t >= loop || t < 0.0) {
        previewFrom_ = now;
        previewStreak_ = previewStreak_ % 3 + 1;
        t = 0.0;
    }
    if (!seen) return;
    const bool live = ::scene::live();
    const Note sword{"minecraft:netherite_sword", previewStreak_, kills_.load() + unsigned(previewStreak_), 1.f};
    const float tall = 60.f + (text_ ? measure(sword, float(place_.size) / 100.f).y : 0.f), height = b.y - a.y;
    const float sc = unit * (live ? std::min(1.f, height / (tall * unit)) : 0.85f);
    ::scene::land(d, a, b);
    d->PushClipRect(a, b, true);
    const ImVec2 c{std::floor((a.x + b.x) * 0.5f), std::floor(a.y + (!live ? height * 0.45f : text_ ? (height - tall * sc) * 0.5f + 22.f * sc : height * 0.5f))};
    const float mk = sc * 0.9f * float(markerSize_) / 100.f, sinceKill = float(t) - previewKill;
    if (sinceKill < 0.f && everyHit_) hitMarker(d, c, mk, float(t) - (float(t) < previewHits[1] ? previewHits[0] : previewHits[1]));
    scene(d, a, b, c, mk, sc * 0.8f * float(burstSize_) / 100.f, sinceKill, 0x51ED270Bu * uint32_t(previewStreak_));
    if (text_ && sinceKill >= 0.f && sinceKill < shown) {
        Note n{sword.item, previewStreak_, sword.total, 1.f - sinceKill / float(streakGap_)};
        const float in = client::schemeChoice().motion ? easeOut(std::clamp(sinceKill / 0.14f, 0.f, 1.f)) : 1.f, k = sc * float(place_.size) / 100.f;
        const ImVec2 box = measure(n, k);
        const int from = d->VtxBuffer.Size;
        paint(d, {std::floor(c.x - box.x * 0.5f), std::floor(c.y + 30.f * sc + (1.f - in) * 6.f * k)}, n, k, std::min(in, std::clamp((shown - sinceKill) / 0.3f, 0.f, 1.f)));
        hud::dim(d, from, place_.opacity);
    }
    d->PopClipRect();
}

void KillEffects::drawTop() {
    if (theme::buttonRow(i18n::fmt("Kills this session: {}", kills_.load()).c_str(), "Try it")) sample();
    theme::tooltip("Shows a kill with your settings and plays its sound. Press again for a streak. Tries are not counted.");
    pageFrame_ = ImGui::GetFrameCount();
    onFrame(ImGui::GetForegroundDrawList());
    if (!::scene::placed()) return;
    preview();
    theme::gap();
}

void KillEffects::drawSettings() {
    theme::heading("Kill notice");
    flag("Show a notice", text_, "text");
    if (text_) {
        pick("It says", "says", saying, says_);
        if (says_ == 2) {
            static char typed[25];
            std::snprintf(typed, sizeof(typed), "%s", words_.c_str());
            if (theme::field("words", typed, sizeof(typed), "GG", ImGui::GetContentRegionAvail().x).changed) {
                words_ = typed;
                settings()["words"] = words_;
                saved();
            }
            theme::gap(8.f);
        }
        pick("Icon", "icon", itemsShown, icon_);
        auto inks = std::to_array(colors);
        inks[1] = look::plain(place_.face(), place_.face().boxAlpha > 0);
        tint("Text color", "noteColor", inks, noteColor_, noteOwn_);
    }

    theme::heading("Marker on the crosshair");
    pick(nullptr, "marker", markers, marker_);
    if (marker_ != 3) {
        number("Marker size", markerSize_, "markerSize", 50, 200, "%d %%");
        if (marker_ != 1) {
            number("Length of the arms", arms_, "arms", 1, 10, "%d px");
            number("Distance to the middle", reach_, "reach", 1, 14, "%d px");
        }
    }
    tint("Color of marker and effects", "color", colors, color_, own_);

    theme::heading("Kill sound");
    flag("Play a sound", playSound_, "soundOn");
    if (playSound_) {
        flag("Higher with each kill in a streak", rise_, "rise");
        theme::holdSolid();
        if (sound_.draw(settings())) saved();
    }

    theme::heading("Every hit");
    flag("A small marker on every hit", everyHit_, "everyHit");
    if (everyHit_) {
        theme::Swatch shades[std::size(colors)];
        std::copy(std::begin(colors), std::end(colors), shades);
        const unsigned kill = color_ >= lastColor ? own_.rgb() : colors[size_t(color_.load())].rgb;
        shades[0] = {"Like the kill marker", kill};
        tint("Color on a hit", "hitColor", shades, hitColor_, hitOwn_);
    }
    if (flag("A sound on every hit", hitAudio_, "hitSoundOn") && hitAudio_) hitSound_.prepare();
    if (hitAudio_) {
        theme::holdSolid();
        if (hitSound_.draw(settings())) saved();
    }

    theme::heading("What counts");
    if (flag("Animals and mobs too", mobs_, "mobs", "Off, only hits on players and their deaths count.") && mobs_ && enabled()) events::startMobs();
    theme::hint("Some servers never report a death to the game, for example when players respawn at once. Nothing shows there.");

    theme::heading("More effects");
    number("Edge flash", flash_, "flash", 0, 100, flash_ ? "%d %%" : "Off", "The edges of the screen light up in your color for a moment.");
    flag("Crystal shards", shards_, "shards");
    flag("Rings", rings_, "rings");
    flag("Hearts", hearts_, "hearts");
    if (shards_ || rings_ || hearts_) number("Burst size", burstSize_, "burstSize", 50, 200, "%d %%");
    if (!client::schemeChoice().motion) theme::hint("Animations are off on the Look page, so shards, rings, hearts and sparks rest.");
}

void KillEffects::drawRare() {
    number("Hit within", window_, "window", 3, 30, "%d s", "How long before the death you hit the target, or a crystal next to it.");
    number("Streak within", streakGap_, "streakGap", 5, 60, "%d s", "The next kill within this time continues the streak.");
    if (marker_ != 3) number("Marker stays for", markerMs_, "markerMs", 200, 1500, "%d ms");
    if (!text_) return;
    flag("Stay until the streak ends", stay_, "stay");
    float seconds = float(length_) / 1000.f;
    if (!stay_ && theme::sliderf("Shown for", &seconds, 1.f, 4.f, 0.1f, 1.8f, i18n::tr("%.1f s"))) {
        length_ = int(std::lround(seconds * 10.f)) * 100;
        settings()["length"] = length_.load();
        saved();
    }
    flag("One mark per kill", marks_, "marks", "A small mark for every kill of the streak, ten at most.");
    flag("Kills this session", counter_, "counter");
    flag("Time left for the streak", timer_, "timer", "A bar that runs out while the next kill still counts for the streak.");
}

static const i18n::Entry german[] = {
    {"Marker, streak and sound per kill.", "Marker, Serie und Ton pro Kill."},
    {"Marks a kill on your crosshair, counts your streak and plays a sound. A kill counts as yours when you hit "
     "the target, or a crystal next to it, shortly before it died.",
     "Markiert einen Kill am Fadenkreuz, zählt deine Serie und spielt einen Ton. Ein Kill zählt als deiner, wenn du das Ziel "
     "oder einen Kristall daneben kurz vorher getroffen hast."},
    {"Kill", "Kill"},
    {"{} kills", "{} Kills"},
    {"{} this session", "{} in dieser Sitzung"},
    {"Kills this session: {}", "Kills in dieser Sitzung: {}"},
    {"Try it", "Ausprobieren"},
    {"Shows a kill with your settings and plays its sound. Press again for a streak. Tries are not counted.",
     "Zeigt einen Kill mit deinen Einstellungen und spielt seinen Ton. Noch einmal drücken gibt eine Serie. Versuche zählen nicht."},
    {"Kill notice", "Kill-Anzeige"},
    {"Show a notice", "Kill-Anzeige zeigen"},
    {"It says", "Text"},
    {"Number", "Zahl"},
    {"Words", "Wörter"},
    {"Your own", "Eigener"},
    {"Icon", "Symbol"},
    {"What you used", "Deine Waffe"},
    {"Sword", "Schwert"},
    {"End Crystal", "End-Crystal"},
    {"No icon", "Keins"},
    {"Text color", "Textfarbe"},
    {"One mark per kill", "Ein Zeichen pro Kill"},
    {"A small mark for every kill of the streak, ten at most.", "Ein kleines Zeichen für jeden Kill der Serie, höchstens zehn."},
    {"Kills this session", "Kills dieser Sitzung"},
    {"Time left for the streak", "Restzeit der Serie"},
    {"A bar that runs out while the next kill still counts for the streak.",
     "Ein Balken, der abläuft, solange der nächste Kill noch zur Serie zählt."},
    {"Stay until the streak ends", "Stehen lassen, bis die Serie endet"},
    {"Shown for", "Sichtbar für"},
    {"%.1f s", "%.1f s"},
    {"%d s", "%d s"},
    {"Marker on the crosshair", "Marker am Fadenkreuz"},
    {"Cross", "Kreuz"},
    {"Sparks", "Funken"},
    {"Both", "Beides"},
    {"No marker", "Keiner"},
    {"Marker size", "Marker-Größe"},
    {"Length of the arms", "Länge der Arme"},
    {"Distance to the middle", "Abstand zur Mitte"},
    {"Marker stays for", "Marker bleibt"},
    {"Color of marker and effects", "Farbe von Marker und Effekten"},
    {"Accent", "Akzentfarbe"},
    {"White", "Weiß"},
    {"Red", "Rot"},
    {"Pink", "Rosa"},
    {"Gold", "Gold"},
    {"Purple", "Lila"},
    {"Mint", "Minze"},
    {"Sky", "Himmel"},
    {"Every hit", "Bei jedem Treffer"},
    {"A small marker on every hit", "Ein kleiner Marker bei jedem Treffer"},
    {"Like the kill marker", "Wie der Kill-Marker"},
    {"Color on a hit", "Farbe beim Treffer"},
    {"A sound on every hit", "Ein Ton bei jedem Treffer"},
    {"Animals and mobs too", "Auch Tiere und Mobs"},
    {"Off, only hits on players and their deaths count.", "Aus zählen nur Treffer auf Spieler und ihr Tod."},
    {"Kill sound", "Kill-Ton"},
    {"Play a sound", "Einen Ton spielen"},
    {"Higher with each kill in a streak", "Höher mit jedem Kill einer Serie"},
    {"More effects", "Weitere Effekte"},
    {"Edge flash", "Rand-Blitz"},
    {"Off", "Aus"},
    {"The edges of the screen light up in your color for a moment.", "Die Bildschirmränder leuchten kurz in deiner Farbe auf."},
    {"Crystal shards", "Kristallsplitter"},
    {"Rings", "Ringe"},
    {"Hearts", "Herzen"},
    {"Burst size", "Effekt-Größe"},
    {"Animations are off on the Look page, so shards, rings, hearts and sparks rest.",
     "Die Animationen sind auf der Seite Aussehen aus, deshalb ruhen Splitter, Ringe, Herzen und Funken."},
    {"What counts", "Was zählt"},
    {"Hit within", "Treffer innerhalb"},
    {"How long before the death you hit the target, or a crystal next to it.",
     "Wie lange vor dem Tod du das Ziel oder einen Kristall daneben getroffen hast."},
    {"Streak within", "Serie innerhalb"},
    {"The next kill within this time continues the streak.", "Der nächste Kill in dieser Zeit setzt die Serie fort."},
    {"Some servers never report a death to the game, for example when players respawn at once. Nothing shows there.",
     "Manche Server melden dem Spiel keinen Tod, zum Beispiel wenn man sofort neu spawnt. Dort zeigt sich nichts."},
};
static const i18n::Table table(german);
