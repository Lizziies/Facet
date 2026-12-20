#include "FightStats.hpp"
#include "ItemGlow.hpp"
#include "ItemIcons.hpp"
#include "core/Client.hpp"
#include "core/Config.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Equipment.hpp"
#include "game/Events.hpp"
#include "game/Game.hpp"
#include "game/Inventory.hpp"
#include "game/World.hpp"
#include "hook/Input.hpp"
#include "hook/Net.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <ctime>
#include <string>
#include <utility>
#include <vector>

namespace {

struct Kind {
    const char* id;
    int icon;
    // using one starts a fight; the others only count while one runs
    bool starts;
};

// totems first: a totem that leaves the inventory is a pop
constexpr Kind kinds[FightStats::KindCount] = {
    {"minecraft:totem_of_undying", ItemGlow::Totem, true},
    {"minecraft:end_crystal", ItemGlow::Crystal, true},
    {"minecraft:respawn_anchor", ItemGlow::Anchor, true},
    {"minecraft:glowstone", ItemGlow::Glowstone, false},
    {"minecraft:obsidian", ItemGlow::Obsidian, false},
    {"minecraft:ender_pearl", ItemGlow::Pearl, false},
    {"minecraft:golden_apple", ItemGlow::GoldenApple, false},
    {"minecraft:enchanted_golden_apple", ItemGlow::EnchantedApple, false},
    {"minecraft:experience_bottle", ItemGlow::XpBottle, false},
};

int kindOf(uintptr_t item) {
    std::string id = equip::itemId(item);
    for (int k = 0; k < FightStats::KindCount; k++)
        if (id == kinds[k].id) return k;
    return -1;
}

constexpr const char* places[] = {"Top", "Middle", "Bottom"};
constexpr const char* headlines[] = {"Plain", "Verdict"};
constexpr const char* bestsFrom[] = {"This session", "All time"};
constexpr size_t kept = 20;
// A player uses at most one item a tick. More leaving at once, or three kinds together, is a death or a new kit:
// the fight is over and none of it was used.
constexpr int wipeItems = 5, wipeKinds = 3;
// without a player tick for this long the world is gone, and so is the fight
constexpr ULONGLONG lostMs = 1500;

FightStats* owner = nullptr;

void event(const game::Ref& who, int id) {
    if (owner && id == events::Totem) owner->popped(who);
}

std::string clock(float seconds) {
    int s = std::max(0, int(seconds + 0.5f));
    return std::to_string(s / 60) + ":" + (s % 60 < 10 ? "0" : "") + std::to_string(s % 60);
}

std::string longClock(double seconds) {
    long long s = std::max(0LL, (long long)(seconds + 0.5));
    if (s < 3600) return clock(float(s));
    long long m = s / 60 % 60;
    return std::to_string(s / 3600) + ":" + (m < 10 ? "0" : "") + std::to_string(m) + ":" + (s % 60 < 10 ? "0" : "") +
           std::to_string(s % 60);
}

std::string ago(long long when) {
    long long s = std::max(0LL, (long long)std::time(nullptr) - when);
    if (!when || s < 60) return i18n::tr("just now");
    if (s < 3600) return i18n::fmt("{} min ago", s / 60);
    if (s < 86400) return i18n::fmt("{} h ago", s / 3600);
    return i18n::fmt("{} d ago", s / 86400);
}

const char* verdict(const FightStats::Recap& r) {
    if (r.dealt < 0) return "Fight over";
    if (r.dealt > 0 && r.pops() == 0) return "Flawless";
    if (r.dealt > r.pops()) return "You won the pops";
    if (r.dealt < r.pops()) return "They won the pops";
    return r.dealt > 0 ? "Even pops" : "Fight over";
}

ImVec2 textSize(ImFont* f, float size, const std::string& t) { return f->CalcTextSizeA(size, FLT_MAX, 0.f, t.c_str()); }

void textAt(ImDrawList* d, ImFont* f, float size, ImVec2 p, ImU32 c, const std::string& t) {
    d->AddText(f, size, {std::round(p.x), std::round(p.y)}, c, t.c_str());
}

struct Cell {
    std::string value;
    const char* label;
    bool beat;
    // counted up from 0 while the card comes in; -1 for values that are not counts
    int number = -1;
    float w = 0.f;
};

// what the card holds and how large it is, worked out once for measuring and drawing
struct Card {
    float k = 1.f, numMul = 1.f, textMul = 1.f, pad = 0.f, header = 0.f, cellH = 0.f, itemsH = 0.f, icon = 0.f;
    float w = 0.f, h = 0.f;
    std::string title, time;
    std::vector<Cell> cells;
    std::vector<std::pair<int, std::string>> items;
};

}

FightStats::FightStats()
    : Module("Fight Stats",
             "After every fight a card shows how it went: how long it ran, your hits on players and on crystals, the "
             "totems you and the other players popped, your top CPS, your ping and the crystals, anchors, pearls and "
             "apples it took. Facet reads it all from your own inventory, your hits and the pops the server reports for "
             "the players you fought, so it sends nothing. A fight starts with a hit, a pop or a placed crystal or anchor and ends after a "
             "few quiet seconds, when you die or when you leave the world. Your bests and the last 20 fights stay "
             "after the game closes.") ,
      tally_(kindOf) {
    present("Fight Stats", "Crystal", "fight", "A short summary card after every fight.");
    game::onAttack([this](const game::Ref& e) {
        if (!enabled() || client::unloading()) return;
        bool crystal = game::isCrystal(e);
        attacked(!crystal && game::isPlayer(e), crystal);
    });
    world::onTick([this](uintptr_t player) { tick(player); }, "Fight Stats tick");
    owner = this;
    events::onPlayer(event);
}

void FightStats::readSettings() {
    stay_ = std::clamp(setting("stay", 10), 3, 30);
    quiet_ = std::clamp(setting("quiet", 8), 3, 30);
    shortest_ = std::clamp(setting("shortest", 5), 0, 60);
    size_ = std::clamp(setting("size", 100), 60, 200);
    numScale_ = std::clamp(setting("numScale", 100), 60, 160);
    textScale_ = std::clamp(setting("textScale", 100), 60, 160);
    where_ = std::clamp(setting("place", 0), 0, int(std::size(places)) - 1);
    hideDelayMs_ = std::clamp(setting("hideDelayMs", 0), 0, 1000);
    showInMenus_ = setting("showInMenus", false);
    showHits_ = setting("hits", true);
    showCrystals_ = setting("crystals", true);
    showPops_ = setting("pops", true);
    showCps_ = setting("cps", true);
    showPing_ = setting("ping", true);
    showItems_ = setting("items", true);
    showDealt_ = setting("dealt", true);
    countUp_ = setting("countUp", true);
    headline_ = std::clamp(setting("headline", 1), 0, int(std::size(headlines)) - 1);
    bests_ = std::clamp(setting("bests", 1), 0, int(std::size(bestsFrom)) - 1);
    load();
    if (enabled() && showDealt_) events::start();
}

// The record sits beside "settings" in the module's config entry, so a profile neither carries nor replaces it. Read
// once at start; the render thread keeps it from then on.
void FightStats::load() {
    if (std::exchange(loaded_, true)) return;
    const auto& m = config::module(name());
    auto it = m.find("record");
    if (it == m.end() || !it->is_object()) return;
    const auto& rec = *it;
    auto num = [](const nlohmann::json& o, const char* key) { return config::read(o, key, 0); };
    if (auto b = rec.find("best"); b != rec.end()) {
        allBest_.hits = num(*b, "hits");
        allBest_.crystals = num(*b, "crystals");
        allBest_.topCps = num(*b, "cps");
        allBest_.dealt = num(*b, "dealt");
    }
    if (auto t = rec.find("total"); t != rec.end()) {
        total_.fights = num(*t, "fights");
        total_.seconds = config::read(*t, "seconds", 0.0);
        total_.hits = config::read(*t, "hits", 0LL);
        total_.crystals = config::read(*t, "crystals", 0LL);
        total_.pops = config::read(*t, "pops", 0LL);
        total_.dealt = config::read(*t, "dealt", 0LL);
    }
    auto h = rec.find("history");
    if (h == rec.end() || !h->is_array()) return;
    std::deque<Recap> recaps;
    for (const auto& e : *h) {
        if (recaps.size() >= kept || !e.is_object()) break;
        Recap r;
        r.seconds = config::read(e, "seconds", 0.f);
        r.hits = num(e, "hits");
        r.crystals = num(e, "crystals");
        r.topCps = num(e, "cps");
        r.ping = config::read(e, "ping", -1);
        r.dealt = config::read(e, "dealt", -1);
        r.when = config::read(e, "when", 0LL);
        r.earlier = true;
        if (auto u = e.find("used"); u != e.end() && u->is_array())
            for (size_t k = 0; k < r.used.size() && k < u->size(); k++)
                r.used[k] = (*u)[k].is_number_integer() ? std::max(0, (*u)[k].get<int>()) : 0;
        recaps.push_back(r);
    }
    std::scoped_lock g(lock_);
    recaps_ = std::move(recaps);
}

void FightStats::writeRecord() {
    std::deque<Recap> recaps;
    {
        std::scoped_lock g(lock_);
        recaps = recaps_;
    }
    nlohmann::json history = nlohmann::json::array();
    for (const Recap& r : recaps) {
        nlohmann::json used = nlohmann::json::array();
        for (int u : r.used) used.push_back(u);
        history.push_back({{"when", r.when}, {"seconds", std::round(r.seconds * 10.f) / 10.f}, {"hits", r.hits},
                           {"crystals", r.crystals}, {"cps", r.topCps}, {"ping", r.ping}, {"dealt", r.dealt},
                           {"used", used}});
    }
    config::module(name())["record"] = {
        {"best", {{"hits", allBest_.hits}, {"crystals", allBest_.crystals}, {"cps", allBest_.topCps}, {"dealt", allBest_.dealt}}},
        {"total", {{"fights", total_.fights}, {"seconds", std::round(total_.seconds)}, {"hits", total_.hits},
                   {"crystals", total_.crystals}, {"pops", total_.pops}, {"dealt", total_.dealt}}},
        {"history", history}};
    saved();
}

// render thread, once per new card, after the card took its bests
void FightStats::store(const Recap& r) {
    allBest_.hits = std::max(allBest_.hits, r.hits);
    allBest_.crystals = std::max(allBest_.crystals, r.crystals);
    allBest_.topCps = std::max(allBest_.topCps, r.topCps);
    allBest_.dealt = std::max(allBest_.dealt, r.dealt);
    total_.fights++;
    total_.seconds += r.seconds;
    total_.hits += r.hits;
    total_.crystals += r.crystals;
    total_.pops += r.pops();
    total_.dealt += std::max(0, r.dealt);
    writeRecord();
}

// the inventory and the fight's end come from the player tick; hits alone would leave a fight open forever
bool FightStats::available() const {
#ifdef FACET_SHOTS
    // screenshot builds show the card outside the game
    return true;
#endif
    return world::hooked();
}

bool FightStats::draws() const {
    if (hasPending_ || (fighting_ && GetTickCount64() - lastTick_ > lostMs)) return true;
    if (!showing_) return false;
#ifdef FACET_SHOTS
    return true;
#else
    return showInMenus_.load(std::memory_order_relaxed) || ui::menuOpen() || !input::menuScreen(unsigned(hideDelayMs_.load(std::memory_order_relaxed)));
#endif
}

void FightStats::onEnable() {
    input::countClicks(true);
    if (showDealt_) events::start();
}

void FightStats::onDisable() {
    input::countClicks(false);
    std::scoped_lock g(lock_);
    active_ = pending_ = false;
    fighting_ = hasPending_ = false;
    showing_ = false;
}

float FightStats::scale() const { return ui::scale() * float(size_.load()) / 100.f; }

void FightStats::begin(ULONGLONG now) {
    fight_ = {};
    fight_.start = fight_.last = now;
    active_ = true;
    fighting_ = true;
}

void FightStats::finish() {
    active_ = false;
    fighting_ = false;
    const Fight& f = fight_;
    float seconds = float(f.last - f.start) / 1000.f;
    if (f.hits + f.crystals + f.used[0] + f.dealt < 3 || seconds < float(shortest_)) return;
    Recap r;
    r.seconds = seconds;
    r.hits = f.hits;
    r.crystals = f.crystals;
    r.used = f.used;
    r.topCps = f.topCps;
    r.ping = f.pingCount ? int(f.pingSum / f.pingCount) : -1;
    r.dealt = showDealt_ && events::hooked() ? f.dealt : -1;
    r.when = (long long)std::time(nullptr);
    recaps_.push_front(r);
    if (recaps_.size() > kept) recaps_.pop_back();
    pending_ = true;
    hasPending_ = true;
    static bool told = false;
    if (!std::exchange(told, true)) logger::info("fight stats: first fight recorded, {} s", int(seconds));
}

void FightStats::attacked(bool player, bool crystal) {
    if (!player && !crystal) return;
    ULONGLONG now = GetTickCount64();
    std::scoped_lock g(lock_);
    if (!active_) begin(now);
    fight_.last = now;
    if (player) fight_.hits++;
    else fight_.crystals++;
}

// Game thread, from the player event hook: a totem of another player counts when the local player struck them, or a
// crystal next to them, since the fight began. events::fought reads the game, so it runs before the lock.
void FightStats::popped(const game::Ref& who) {
    if (!enabled() || !showDealt_ || client::unloading()) return;
    ULONGLONG now = GetTickCount64(), since;
    {
        std::scoped_lock g(lock_);
        if (!active_) return;
        since = now - fight_.start;
    }
    if (!events::fought(who, unsigned(since) + 1000u)) return;
    std::scoped_lock g(lock_);
    if (!active_) return;
    fight_.dealt++;
    fight_.last = now;
}

// Game thread, once per tick. The game is read before the lock is taken, so no fault can leave it held.
void FightStats::tick(uintptr_t player) {
    if (!enabled() || client::unloading()) return;
    ULONGLONG now = GetTickCount64();
    lastTick_ = now;
    std::array<int, KindCount> sums{};
    bool read = tally_.read(player, sums);
    bool moved = player != player_;
    player_ = player;
    std::array<int, KindCount> gone{};
    int items = 0, kindsGone = 0;
    bool starts = false;
    if (read && carriedKnown_ && !moved) {
        for (int k = 0; k < KindCount; k++) {
            int d = carried_[size_t(k)] - sums[size_t(k)];
            if (d <= 0) continue;
            gone[size_t(k)] = d;
            items += d;
            kindsGone++;
            starts |= kinds[k].starts;
        }
    }
    if (read) carried_ = sums;
    carriedKnown_ = read;
    int cps = input::clicksPerSecond(0);
    int ping = ++ticks_ % 20 == 0 ? net::ping() : -1;

    std::scoped_lock g(lock_);
    if (moved || items >= wipeItems || kindsGone >= wipeKinds) {
        if (active_) finish();
        return;
    }
    if (starts && !active_) begin(now);
    if (!active_) return;
    if (items) {
        for (size_t k = 0; k < gone.size(); k++) fight_.used[k] += gone[k];
        fight_.last = now;
    }
    fight_.topCps = std::max(fight_.topCps, cps);
    if (ping >= 0) {
        fight_.pingSum += ping;
        fight_.pingCount++;
    }
    if (now - fight_.last > ULONGLONG(quiet_) * 1000) finish();
}

namespace {

// show: hits, crystals, your pops, top CPS, ping, items, enemy pops, the verdict as the title
Card layout(const FightStats::Recap& r, const FightStats::Recap* best, float k, const std::array<bool, 8>& show,
            float numMul, float textMul) {
    Card c;
    c.k = k;
    c.numMul = numMul;
    c.textMul = textMul;
    c.pad = std::round(12.f * k);
    c.icon = std::round(18.f * k);
    c.title = i18n::tr(show[7] ? verdict(r) : "Fight over");
    c.time = clock(r.seconds);
    float titleSz = 14.f * k * textMul, timeSz = 12.5f * k * numMul;
    float valueSz = 20.f * k * numMul, labelSz = 11.f * k * textMul, itemSz = 12.5f * k * numMul;
    float titleH = textSize(theme::bold(), titleSz, c.title).y;
    float timeH = textSize(theme::mono(), timeSz, c.time).y;
    c.header = std::max(std::round(30.f * k), std::ceil(std::max(titleH, timeH) + 12.f * k));
    float valueH = textSize(theme::mono(), valueSz, "0").y;
    float labelH = 0.f;
    float itemH = textSize(theme::mono(), itemSz, "0").y;
    auto add = [&](bool on, int value, const char* label, int bestValue) {
        if (on) {
            float lh = textSize(theme::regular(), labelSz, i18n::tr(label)).y;
            labelH = std::max(labelH, lh);
            c.cells.push_back({std::to_string(value), label, best && value > bestValue, value});
        }
    };
    bool duel = show[6] && r.dealt >= 0;
    add(show[0], r.hits, "Hits", best ? best->hits : 0);
    add(show[1], r.crystals, "Crystals", best ? best->crystals : 0);
    add(duel, r.dealt, "Enemy pops", best ? best->dealt : 0);
    add(show[2], r.pops(), duel ? "Your pops" : "Pops", INT32_MAX);
    add(show[3], r.topCps, "Top CPS", best ? best->topCps : 0);
    if (show[4] && r.ping >= 0) {
        float lh = textSize(theme::regular(), labelSz, i18n::tr("Ping (ms)")).y;
        labelH = std::max(labelH, lh);
        c.cells.push_back({std::to_string(r.ping), "Ping (ms)", false});
    }
    if (show[5])
        for (int i = 1; i < FightStats::KindCount; i++)
            if (r.used[size_t(i)] > 0) c.items.push_back({i, std::to_string(r.used[size_t(i)])});
    c.cellH = std::max(std::round(46.f * k), std::ceil(valueH + labelH + 14.f * k));
    c.itemsH = std::max(std::round(30.f * k), std::ceil(std::max(c.icon, itemH) + 10.f * k));

    float cells = 0.f;
    for (auto& cell : c.cells) {
        float vw = textSize(theme::mono(), valueSz, cell.value).x, lw = textSize(theme::regular(), labelSz, i18n::tr(cell.label)).x;
        cell.w = std::ceil(std::max({58.f * k, vw + 16.f * k, lw + 16.f * k}));
        cells += cell.w;
    }
    float items = c.pad * 2.f;
    for (size_t i = 0; i < c.items.size(); i++)
        items += c.icon + 4.f * k + textSize(theme::mono(), itemSz, c.items[i].second).x + (i ? 12.f * k : 0.f);
    float head = c.pad * 2.f + textSize(theme::bold(), titleSz, c.title).x + 24.f * k +
                 textSize(theme::mono(), timeSz, c.time).x;
    c.w = std::round(std::max({240.f * k, head, cells, c.items.empty() ? 0.f : items}));
    // the cells share out what is left of the width
    if (!c.cells.empty() && cells < c.w) {
        float extra = (c.w - cells) / float(c.cells.size());
        for (auto& cell : c.cells) cell.w += extra;
    }
    c.h = c.header + (c.cells.empty() ? 0.f : c.cellH) + (c.items.empty() ? 0.f : c.itemsH + 1.f);
    if (c.cells.empty() && c.items.empty()) c.h += std::round(8.f * k);
    return c;
}

// grow runs from 0 to 1 while the numbers count up
void paint(ImDrawList* d, const Card& c, ImVec2 a, float alpha, float left, float grow) {
    float k = c.k;
    float titleSz = 14.f * k * c.textMul, timeSz = 12.5f * k * c.numMul;
    float valueSz = 20.f * k * c.numMul, labelSz = 11.f * k * c.textMul, itemSz = 12.5f * k * c.numMul;
    ImVec2 b{a.x + c.w, a.y + c.h};
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    theme::card(d, a, b, c.header, left);
    float mid = a.y + std::floor(c.header * 0.5f);
    ImVec2 ts = textSize(theme::bold(), titleSz, c.title), cs = textSize(theme::mono(), timeSz, c.time);
    textAt(d, theme::bold(), titleSz, {a.x + c.pad, mid - ts.y * 0.5f - 1.f * k}, theme::text(1.f), c.title);
    textAt(d, theme::mono(), timeSz, {b.x - c.pad - cs.x, mid - cs.y * 0.5f - 1.f * k}, theme::muted(1.f), c.time);

    float y = a.y + c.header, x = a.x;
    for (size_t i = 0; i < c.cells.size(); i++) {
        const Cell& cell = c.cells[i];
        if (i) d->AddRectFilled({std::round(x), y + 8.f * k}, {std::round(x) + 1.f, y + c.cellH - 8.f * k}, theme::line(1.f));
        std::string label = i18n::tr(cell.label);
        std::string value = cell.number >= 0 && grow < 1.f ? std::to_string(int(std::round(float(cell.number) * grow))) : cell.value;
        ImVec2 vs = textSize(theme::mono(), valueSz, value), ls = textSize(theme::regular(), labelSz, label);
        float cx = x + cell.w * 0.5f;
        // a beaten best lights up once its number has arrived
        bool lit = cell.beat && grow >= 1.f;
        textAt(d, theme::mono(), valueSz, {cx - vs.x * 0.5f, y + 6.f * k}, lit ? theme::accent2(1.f) : theme::text(1.f), value);
        textAt(d, theme::regular(), labelSz, {cx - ls.x * 0.5f, y + c.cellH - ls.y - 6.f * k}, theme::muted(1.f), label);
        x += cell.w;
    }
    if (!c.cells.empty()) y += c.cellH;

    if (!c.items.empty()) {
        d->AddRectFilled({a.x, y}, {b.x, y + 1.f}, theme::line(1.f));
        y += 1.f;
        x = a.x + c.pad;
        float iy = std::round(y + (c.itemsH - c.icon) * 0.5f);
        for (auto& [kind, count] : c.items) {
            icons::draw(d, kinds[kind].icon, {x, iy}, c.icon, alpha);
            x += c.icon + 4.f * k;
            ImVec2 ns = textSize(theme::mono(), itemSz, count);
            textAt(d, theme::mono(), itemSz, {x, iy + (c.icon - ns.y) * 0.5f}, theme::text(1.f), count);
            x += ns.x + 12.f * k;
        }
    }
    ImGui::PopStyleVar();
}

}

void FightStats::showCard(const Recap& r) {
    card_ = r;
    best_ = {};
    bool earlier = false;
    if (bests_ == 1) {
        best_ = allBest_;
        earlier = total_.fights > 0;
    } else {
        for (size_t i = 1; i < recaps_.size(); i++) {
            if (recaps_[i].earlier) continue;
            best_.hits = std::max(best_.hits, recaps_[i].hits);
            best_.crystals = std::max(best_.crystals, recaps_[i].crystals);
            best_.topCps = std::max(best_.topCps, recaps_[i].topCps);
            best_.dealt = std::max(best_.dealt, recaps_[i].dealt);
            earlier = true;
        }
    }
    // the first fight has nothing to beat
    if (!earlier) best_.hits = best_.crystals = best_.topCps = best_.dealt = INT32_MAX;
    shownAt_ = ImGui::GetTime();
    showing_ = true;
}

void FightStats::onFrame(ImDrawList* draw) {
    if (fighting_ && GetTickCount64() - lastTick_ > lostMs) {
        std::scoped_lock g(lock_);
        if (active_) finish();
    }
    if (hasPending_.exchange(false)) {
        Recap fresh;
        bool got = false;
        {
            std::scoped_lock g(lock_);
            if (pending_ && !recaps_.empty()) {
                showCard(recaps_.front());
                fresh = recaps_.front();
                got = true;
            }
            pending_ = false;
        }
        if (got) store(fresh);
    }
    if (!showing_) return;
#ifndef FACET_SHOTS
    if (!showInMenus_.load(std::memory_order_relaxed) && !ui::menuOpen() && input::menuScreen(unsigned(hideDelayMs_.load(std::memory_order_relaxed)))) return;
#endif
    double t = ImGui::GetTime() - shownAt_;
    float stay = float(stay_.load()), fade = 0.3f;
    if (t > stay + fade) {
        showing_ = false;
        return;
    }
    float in = std::clamp(float(t) / 0.16f, 0.f, 1.f);
    float alpha = in * std::clamp((stay + fade - float(t)) / fade, 0.f, 1.f);
    float left = 1.f - std::clamp(float(t) / stay, 0.f, 1.f);
    float k = scale(), sc = ui::scale();
    std::array<bool, 8> show{showHits_, showCrystals_, showPops_, showCps_, showPing_, showItems_, showDealt_, headline_ == 1};
    Card c = layout(card_, &best_, k, show, float(numScale_.load(std::memory_order_relaxed)) / 100.f,
                    float(textScale_.load(std::memory_order_relaxed)) / 100.f);
    float grow = 1.f;
    if (countUp_ && client::schemeChoice().motion) {
        float u = std::clamp((float(t) - 0.12f) / 0.7f, 0.f, 1.f);
        grow = 1.f - (1.f - u) * (1.f - u) * (1.f - u);
    }
    ImVec2 display = ImGui::GetIO().DisplaySize;
    float y = where_ == 0 ? 26.f * sc : where_ == 1 ? display.y * 0.5f - c.h - 48.f * sc : display.y - c.h - 110.f * sc;
    if (client::schemeChoice().motion) y -= (1.f - in) * 10.f * k;
    // a card asked for from the menu shows above it
    ImDrawList* d = ui::menuOpen() ? ImGui::GetForegroundDrawList() : draw;
    paint(d, c, {std::round((display.x - c.w) * 0.5f), std::round(y)}, alpha, left, grow);
}

void FightStats::sample() {
    Recap r;
    r.seconds = 84.f;
    r.hits = 23;
    r.crystals = 31;
    r.used = {2, 28, 3, 9, 12, 1, 2, 0, 16};
    r.topCps = 14;
    r.ping = net::ping();
    r.dealt = 3;
    std::scoped_lock g(lock_);
    showCard(r);
}

void FightStats::history() {
    std::deque<Recap> recaps;
    {
        std::scoped_lock g(lock_);
        recaps = recaps_;
    }
    theme::heading("Last fights");
    if (recaps.empty()) {
        theme::hint("No fight yet. The last 20 fights stay here, also after the game closes.");
    } else {
        for (size_t i = 0; i < std::min<size_t>(recaps.size(), 6); i++) {
            const Recap& r = recaps[i];
            std::string when = ago(r.when);
            std::string line = r.dealt >= 0 ? i18n::fmt("{}  ·  {} hits  ·  {} crystals  ·  {} : {} pops", clock(r.seconds), r.hits, r.crystals, r.dealt, r.pops())
                                            : i18n::fmt("{}  ·  {} hits  ·  {} crystals  ·  {} pops", clock(r.seconds), r.hits, r.crystals, r.pops());
            theme::stat(when.c_str(), line);
        }
        if (theme::button("Show the last card")) {
            std::scoped_lock g(lock_);
            if (!recaps_.empty()) showCard(recaps_.front());
        }
        if (theme::button("Clear the list")) {
            {
                std::scoped_lock g(lock_);
                recaps_.clear();
            }
            writeRecord();
        }
    }
    theme::heading("All time");
    if (!total_.fights) {
        theme::hint("Your totals and bests start with your first fight.");
        return;
    }
    theme::stat("Fights", std::to_string(total_.fights));
    theme::stat("Time in fights", longClock(total_.seconds));
    theme::stat("Hits, crystals", std::to_string(total_.hits) + " / " + std::to_string(total_.crystals));
    theme::stat("Pops (enemy : yours)", std::to_string(total_.dealt) + " : " + std::to_string(total_.pops));
    theme::stat("Best hits", std::to_string(allBest_.hits));
    theme::stat("Best crystal hits", std::to_string(allBest_.crystals));
    theme::stat("Best top CPS", std::to_string(allBest_.topCps));
    if (allBest_.dealt > 0) theme::stat("Most enemy pops", std::to_string(allBest_.dealt));
    if (theme::button("Reset all time")) {
        allBest_ = {};
        total_ = {};
        writeRecord();
    }
}

void FightStats::drawSettings() {
    auto toggle = [&](const char* label, std::atomic<bool>& v, const char* key) {
        bool on = v;
        if (!theme::toggleRow(label, on)) return;
        v = !on;
        settings()[key] = !on;
        saved();
    };
    auto slider = [&](const char* label, std::atomic<int>& v, int min, int max, const char* format, const char* key) {
        int value = v;
        if (!theme::slider(label, &value, min, max, i18n::tr(format))) return;
        v = value;
        settings()[key] = value;
        saved();
    };
    // the frame only draws enabled modules; a card asked for from the page shows while the module is off too
    if (!enabled()) onFrame(ImGui::GetForegroundDrawList());
    theme::heading("Card");
    if (theme::button("Show a sample card")) sample();
    slider("Size", size_, 60, 200, "%d %%", "size");
    slider("Number size", numScale_, 60, 160, "%d %%", "numScale");
    slider("Letter size", textScale_, 60, 160, "%d %%", "textScale");
    slider("Stays for", stay_, 3, 30, "%d s", "stay");
    int where = where_;
    if (theme::chips("place", places, where)) {
        where_ = where;
        settings()["place"] = where;
        saved();
    }
    toggle("Show in Minecraft menus", showInMenus_, "showInMenus");
    theme::tooltip("Shows this overlay on the title screen, pause menu, settings and inventory. Off by default.");
    if (!showInMenus_.load(std::memory_order_relaxed)) {
        slider("Hide delay", hideDelayMs_, 0, 1000, "%d ms", "hideDelayMs");
        theme::tooltip("How long a Minecraft screen such as pause or the inventory shows before this overlay goes. At 0 ms it goes the moment you press Esc.");
    }
    theme::heading("Show");
    toggle("Hits on players", showHits_, "hits");
    toggle("Crystal hits", showCrystals_, "crystals");
    toggle("Totems popped", showPops_, "pops");
    toggle("Top CPS", showCps_, "cps");
    toggle("Ping", showPing_, "ping");
    theme::hint("The ping shows while the Ping display is on.");
    toggle("Items used", showItems_, "items");
    bool dealt = showDealt_;
    toggle("Other players' pops", showDealt_, "dealt");
    if (showDealt_ && !dealt && enabled()) events::start();
    if (!events::found()) theme::hint("Not available on this version: Facet can't read other players' pops here.");
    else theme::hint("The totems popped by players you hit, or hit with a crystal, in this fight, as the server reports them.");
    toggle("Count the numbers up", countUp_, "countUp");
    int headline = headline_;
    ImVec2 headlineRow = ImGui::GetCursorScreenPos();
    theme::rowLabel("Title", 18.f * ui::scale());
    ImGui::SetCursorScreenPos({headlineRow.x, headlineRow.y + 26.f * ui::scale()});
    if (theme::chips("headline", headlines, headline)) {
        headline_ = headline;
        settings()["headline"] = headline;
        saved();
    }
    theme::hint("Verdict names who won the pops: You won the pops, They won the pops, Even pops or Flawless.");
    int bests = bests_;
    ImVec2 bestsRow = ImGui::GetCursorScreenPos();
    theme::rowLabel("Bests to beat", 18.f * ui::scale());
    ImGui::SetCursorScreenPos({bestsRow.x, bestsRow.y + 26.f * ui::scale()});
    if (theme::chips("bests", bestsFrom, bests)) {
        bests_ = bests;
        settings()["bests"] = bests;
        saved();
    }
    theme::hint(bests_ == 1 ? "Hits, crystal hits, enemy pops and top CPS that beat all your earlier fights light up in your accent."
                            : "Hits, crystal hits, enemy pops and top CPS that beat this session's earlier fights light up in your accent.");
    theme::heading("Fight");
    slider("Ends after", quiet_, 3, 30, "%d s quiet", "quiet");
    slider("Shortest fight", shortest_, 0, 60, "%d s", "shortest");
    theme::hint("Shorter fights, and fights with fewer than three hits and pops, get no card.");
    history();
}

static const i18n::Entry german[] = {
    {"A short summary card after every fight.", "Eine kurze Übersicht nach jedem Kampf."},
    {"After every fight a card shows how it went: how long it ran, your hits on players and on crystals, the "
     "totems you and the other players popped, your top CPS, your ping and the crystals, anchors, pearls and "
     "apples it took. Facet reads it all from your own inventory, your hits and the pops the server reports for "
     "the players you fought, so it sends nothing. A fight starts with a hit, a pop or a placed crystal or anchor "
     "and ends after a few quiet seconds, when you die or when you leave the world. Your bests and the last 20 "
     "fights stay after the game closes.",
     "Nach jedem Kampf zeigt eine Karte, wie er lief: wie lange er dauerte, deine Treffer auf Spieler und auf "
     "Crystals, die Totems, die du und die anderen Spieler gepoppt haben, deine Top-CPS, deinen Ping und die "
     "Crystals, Anchors, Perlen und Äpfel, die er gekostet hat. Facet liest alles aus deinem eigenen Inventar, "
     "deinen Treffern und den Pops, die der Server für die Spieler meldet, mit denen du gekämpft hast, schickt also "
     "nichts. Ein Kampf beginnt mit einem Treffer, einem Pop oder einem gesetzten Crystal oder Anchor und endet nach "
     "ein paar ruhigen Sekunden, wenn du stirbst oder die Welt verlässt. Deine Bestwerte und die letzten 20 Kämpfe "
     "bleiben, auch wenn das Spiel schließt."},
    {"Fight over", "Kampf vorbei"},
    {"Flawless", "Makellos"},
    {"You won the pops", "Pops gewonnen"},
    {"They won the pops", "Pops verloren"},
    {"Even pops", "Pops gleich"},
    {"Enemy pops", "Gegner-Pops"},
    {"Your pops", "Deine Pops"},
    {"Hits", "Treffer"},
    {"Crystals", "Crystals"},
    {"Pops", "Pops"},
    {"Top CPS", "Top-CPS"},
    {"Ping (ms)", "Ping (ms)"},
    {"Card", "Karte"},
    {"Show a sample card", "Beispielkarte zeigen"},
    {"Size", "Größe"},
    {"Number size", "Zahlengröße"},
    {"Letter size", "Buchstabengröße"},
    {"Stays for", "Bleibt"},
    {"%d s", "%d s"},
    {"Top", "Oben"},
    {"Middle", "Mitte"},
    {"Bottom", "Unten"},
    {"Show", "Anzeigen"},
    {"Hits on players", "Treffer auf Spieler"},
    {"Crystal hits", "Treffer auf Crystals"},
    {"Totems popped", "Gepoppte Totems"},
    {"Ping", "Ping"},
    {"The ping shows while the Ping display is on.", "Der Ping erscheint, solange die Ping-Anzeige an ist."},
    {"Items used", "Verbrauchte Items"},
    {"Other players' pops", "Pops der Gegner"},
    {"Not available on this version: Facet can't read other players' pops here.",
     "Auf dieser Version nicht verfügbar: Facet kann die Pops anderer Spieler hier nicht lesen."},
    {"The totems popped by players you hit, or hit with a crystal, in this fight, as the server reports them.",
     "Die Totems, die Spieler in diesem Kampf gepoppt haben, die du getroffen hast, auch mit einem Crystal, so wie "
     "der Server sie meldet."},
    {"Count the numbers up", "Zahlen hochzählen"},
    {"Title", "Titel"},
    {"Plain", "Schlicht"},
    {"Verdict", "Ergebnis"},
    {"Verdict names who won the pops: You won the pops, They won the pops, Even pops or Flawless.",
     "Ergebnis sagt, wer die Pops gewonnen hat: Pops gewonnen, Pops verloren, Pops gleich oder Makellos."},
    {"Bests to beat", "Bestwerte zum Schlagen"},
    {"All time", "Insgesamt"},
    {"Hits, crystal hits, enemy pops and top CPS that beat all your earlier fights light up in your accent.",
     "Treffer, Crystal-Treffer, Gegner-Pops und Top-CPS, die alle deine früheren Kämpfe schlagen, leuchten in "
     "deiner Akzentfarbe."},
    {"Hits, crystal hits, enemy pops and top CPS that beat this session's earlier fights light up in your accent.",
     "Treffer, Crystal-Treffer, Gegner-Pops und Top-CPS, die die früheren Kämpfe dieser Sitzung schlagen, leuchten "
     "in deiner Akzentfarbe."},
    {"Fight", "Kampf"},
    {"Ends after", "Endet nach"},
    {"%d s quiet", "%d s Ruhe"},
    {"Shortest fight", "Kürzester Kampf"},
    {"Shorter fights, and fights with fewer than three hits and pops, get no card.",
     "Kürzere Kämpfe und Kämpfe mit weniger als drei Treffern und Pops bekommen keine Karte."},
    {"This session", "Diese Sitzung"},
    {"Last fights", "Letzte Kämpfe"},
    {"No fight yet. The last 20 fights stay here, also after the game closes.",
     "Noch kein Kampf. Die letzten 20 Kämpfe bleiben hier, auch wenn das Spiel schließt."},
    {"just now", "gerade eben"},
    {"{} min ago", "vor {} min"},
    {"{} h ago", "vor {} h"},
    {"{} d ago", "vor {} T."},
    {"{}  ·  {} hits  ·  {} crystals  ·  {} pops", "{}  ·  {} Treffer  ·  {} Crystals  ·  {} Pops"},
    {"{}  ·  {} hits  ·  {} crystals  ·  {} : {} pops", "{}  ·  {} Treffer  ·  {} Crystals  ·  {} : {} Pops"},
    {"Show the last card", "Letzte Karte zeigen"},
    {"Clear the list", "Liste leeren"},
    {"Your totals and bests start with your first fight.", "Deine Summen und Bestwerte beginnen mit deinem ersten Kampf."},
    {"Fights", "Kämpfe"},
    {"Time in fights", "Zeit in Kämpfen"},
    {"Hits, crystals", "Treffer, Crystals"},
    {"Pops (enemy : yours)", "Pops (Gegner : deine)"},
    {"Best hits", "Meiste Treffer"},
    {"Best crystal hits", "Meiste Crystal-Treffer"},
    {"Best top CPS", "Beste Top-CPS"},
    {"Most enemy pops", "Meiste Gegner-Pops"},
    {"Reset all time", "Gesamtwerte zurücksetzen"},
};
static const i18n::Table table(german);
