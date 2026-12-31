#include "FightStats.hpp"
#include "ItemGlow.hpp"
#include "ItemIcons.hpp"
#include "Scene.hpp"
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
constexpr const char* columnCounts[] = {"2", "3", "4", "6"};
constexpr int columnsOf[] = {2, 3, 4, 6};
constexpr const char* headlines[] = {"Plain", "Verdict"};
constexpr const char* bestsFrom[] = {"This session", "All time"};
constexpr size_t kept = 20;
// A player uses at most one item a tick. More leaving at once, or three kinds together, is a death or a new kit:
// the fight is over and none of it was used.
constexpr int wipeItems = 5, wipeKinds = 3;
// without a player tick for this long the world is gone, and so is the fight
constexpr ULONGLONG lostMs = 1500;

std::atomic<FightStats*> owner{nullptr};

void event(const game::Ref& who, int id) {
    if (FightStats* cur = owner.load(std::memory_order_acquire); cur && id == events::Totem) cur->popped(who);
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
    if (r.dealt > 0 && r.pops() == 0) return "No totem lost";
    if (r.dealt > r.pops()) return "You won the pops";
    if (r.dealt < r.pops()) return "They won the pops";
    return r.dealt > 0 ? "Even pops" : "Fight over";
}

struct Cell {
    std::string value;
    const char* label;
    bool beat;
    int number = -1;
};

struct Types {
    look::Type title, time, value, label, count;
};

struct Card {
    float k = 1.f, pad = 0.f, header = 0.f, cellW = 0.f, cellH = 0.f, itemH = 0.f, icon = 0.f;
    int columns = 3, itemRows = 0;
    ImVec2 size{};
    std::string title, time;
    std::vector<Cell> cells;
    std::vector<std::pair<int, std::string>> items;
};

FightStats::Recap example() {
    FightStats::Recap r;
    r.seconds = 84.f;
    r.hits = 23;
    r.crystals = 31;
    r.used = {2, 28, 3, 9, 12, 1, 2, 0, 16};
    r.topCps = 14;
    r.ping = client::inGame() && net::ping() >= 0 ? net::ping() : 24;
    r.dealt = 3;
    return r;
}

FightStats::Recap beaten() {
    FightStats::Recap r = example();
    r.hits--;
    return r;
}

float tall(const look::Type& t) { return t.base - t.top; }

Types typesOf(const hud::Place& place, float k) {
    const look::Look& l = place.face();
    const float num = k * place.numberMul(), text = k * place.textMul();
    return {look::title(l, 15.f * text), look::figures(l, 14.f * num), look::figures(l, 20.f * num), look::words(l, 12.5f * l.grown * text), look::figures(l, 14.f * num)};
}

float itemWidth(const Card& c, const Types& t, size_t i) { return c.icon + std::round(5.f * c.k) + look::width(t.count, c.items[i].second); }

template <class Each>
int eachItem(const Card& c, const Types& t, float room, Each each) {
    float x = 0.f;
    int row = 0;
    for (size_t i = 0; i < c.items.size(); i++) {
        const float w = itemWidth(c, t, i);
        if (x > 0.f && x + w > room) {
            x = 0.f;
            row++;
        }
        each(i, x, row);
        x += w + std::round(13.f * c.k);
    }
    return c.items.empty() ? 0 : row + 1;
}

Card layout(const hud::Place& place, const FightStats::Recap& r, const FightStats::Recap* best, float k, const std::array<bool, 8>& show, int columns) {
    const Types t = typesOf(place, k);
    Card c;
    c.k = k;
    c.pad = std::round(16.f * k * float(place.face().room) / 100.f);
    c.icon = std::round(20.f * k);
    c.title = i18n::tr(show[7] ? verdict(r) : "Fight over");
    c.time = clock(r.seconds);
    c.header = std::round(std::max(tall(t.title), tall(t.time)) + 25.f * k);
    auto add = [&](bool on, int value, const char* label, int bestValue) {
        if (on) c.cells.push_back({std::to_string(value), label, best && value > bestValue, value});
    };
    const bool duel = show[6] && r.dealt >= 0;
    add(show[0], r.hits, "Hits", best ? best->hits : 0);
    add(show[1], r.crystals, "Crystals", best ? best->crystals : 0);
    add(duel, r.dealt, "Enemy pops", best ? best->dealt : 0);
    add(show[2], r.pops(), duel ? "Your pops" : "Pops", INT32_MAX);
    add(show[3], r.topCps, "Top CPS", best ? best->topCps : 0);
    if (show[4] && r.ping >= 0) c.cells.push_back({std::to_string(r.ping), "Ping (ms)", false});
    if (show[5])
        for (int i = 1; i < FightStats::KindCount; i++)
            if (r.used[size_t(i)] > 0) c.items.push_back({i, std::to_string(r.used[size_t(i)])});

    c.columns = std::max(1, std::min(columns, int(c.cells.size())));
    c.cellW = std::round(62.f * k);
    for (const Cell& cell : c.cells) c.cellW = std::max({c.cellW, look::width(t.value, cell.value), look::width(t.label, i18n::tr(cell.label))});
    c.cellH = std::round(tall(t.value) + tall(t.label) + 9.f * k);
    const float between = std::round(18.f * k), head = look::width(t.title, c.title) + std::round(24.f * k) + look::width(t.time, c.time);
    const float room = std::round(std::max({c.cells.empty() ? 0.f : c.cellW * float(c.columns) + between * float(c.columns - 1), head, 208.f * k}));
    if (c.columns > 1) c.cellW = (room - between * float(c.columns - 1)) / float(c.columns);
    c.itemH = std::round(std::max(c.icon, tall(t.count)) + 7.f * k);
    c.itemRows = eachItem(c, t, room, [](size_t, float, int) {});
    const int rows = c.cells.empty() ? 0 : (int(c.cells.size()) + c.columns - 1) / c.columns;
    float h = c.header + std::round(14.f * k);
    if (rows) h += c.cellH * float(rows) + std::round(15.f * k) * float(rows - 1) + std::round(14.f * k);
    if (c.itemRows) h += c.itemH * float(c.itemRows) + std::round(9.f * k);
    c.size = {room + c.pad * 2.f, std::round(h)};
    return c;
}

void header(ImDrawList* d, const look::Look& l, const Card& c, ImVec2 a, float alpha, float left) {
    const float line = std::max(1.f, std::round(1.5f * c.k)), x0 = a.x + c.pad, x1 = a.x + c.size.x - c.pad, y = a.y + c.header;
    if (l.frame == look::Block && l.boxAlpha > 0) {
        const float in = std::max(1.f, std::round(float(l.frameWidth) * 0.35f * c.k));
        d->AddRectFilled({a.x + in, a.y + in}, {a.x + c.size.x - in, y - line}, theme::headerShade(alpha));
        d->AddRectFilled({a.x + in, a.y + in}, {a.x + c.size.x - in, a.y + in + line}, theme::accent(alpha));
        d->AddRectFilled({a.x + in, y - line}, {a.x + in + std::round((c.size.x - in * 2.f) * left), y}, theme::accent(alpha));
        return;
    }
    const float round = l.corner == look::Round ? line * 0.5f + 0.5f : 0.f;
    d->AddRectFilled({x0, y - line}, {x1, y}, look::fade(look::ink(l, l.boxAlpha > 0), 0.14f * alpha), round);
    if (left > 0.f) d->AddRectFilled({x0, y - line}, {x0 + std::max(line, std::round((x1 - x0) * left)), y}, theme::accent(alpha), round);
}

void paint(ImDrawList* d, const hud::Place& place, const Card& c, ImVec2 a, float alpha, float left, float grow) {
    const look::Look& l = place.face();
    const Types t = typesOf(place, c.k);
    const float k = c.k;
    const bool boxed = l.boxAlpha > 0;
    look::Box box{a, a + c.size};
    box.round = 1.5f;
    look::box(d, l, box, k, alpha);
    header(d, l, c, a, alpha, left);
    const ImU32 ink = look::ink(l, boxed), soft = look::quiet(l, boxed), named = look::names(l, boxed);
    const bool band = l.frame == look::Block && boxed;
    const float mid = a.y + std::round((c.header + std::round((band ? 1.f : 3.f) * k)) * 0.5f), x0 = a.x + c.pad, x1 = a.x + c.size.x - c.pad;
    look::put(d, l, t.title, {x0, mid}, band ? theme::text(1.f) : ink, c.title, k, alpha);
    look::put(d, l, t.time, {x1 - look::width(t.time, c.time), mid}, band ? theme::text(1.f) : soft, c.time, k, alpha);

    const float step = c.columns > 1 ? (x1 - x0 - c.cellW * float(c.columns)) / float(c.columns - 1) + c.cellW : 0.f;
    float y = a.y + c.header + std::round(14.f * k);
    for (size_t i = 0; i < c.cells.size(); i++) {
        const Cell& cell = c.cells[i];
        const int col = int(i) % c.columns;
        if (i && !col) y += c.cellH + std::round(15.f * k);
        const float x = std::round(x0 + step * float(col));
        const std::string value = cell.number >= 0 && grow < 1.f ? std::to_string(int(std::round(float(cell.number) * grow))) : cell.value;
        look::put(d, l, t.value, {x, y + tall(t.value) * 0.5f}, cell.beat && grow >= 1.f ? look::legible(l, boxed, theme::accent2(1.f)) : ink, value, k, alpha);
        look::put(d, l, t.label, {x, y + c.cellH - tall(t.label) * 0.5f}, named, i18n::tr(cell.label), k, alpha);
    }
    if (!c.cells.empty()) y += c.cellH + std::round(14.f * k);
    eachItem(c, t, x1 - x0, [&](size_t i, float x, int row) {
        const float top = y + float(row) * c.itemH, middle = top + c.itemH * 0.5f;
        icons::draw(d, kinds[c.items[i].first].icon, {std::round(x0 + x), std::round(middle - c.icon * 0.5f)}, c.icon, alpha);
        look::put(d, l, t.count, {x0 + x + c.icon + std::round(5.f * k), middle}, ink, c.items[i].second, k, alpha);
    });
}

}

FightStats::FightStats()
    : Module("Fight Stats",
             "After every fight a card shows how it went: time, hits, crystals, popped totems, CPS, ping and the items it "
             "took. Your bests and the last 20 fights are kept.") ,
      tally_(kindOf) {
    present("Fight Stats", "Crystal", "fight", "A short summary after every fight.");
    game::onAttack([this](const game::Ref& e) {
        if (!enabled() || client::unloading()) return;
        bool crystal = game::isCrystal(e);
        attacked(!crystal && game::isPlayer(e), crystal);
    });
    world::onTick([this](uintptr_t player) { tick(player); }, "Fight Stats tick");
    owner = this;
    events::onPlayer(event);
    hud::add({this, &place_,
              [this](float k) {
                  const Recap r = example();
                  return layout(place_, r, nullptr, k, shows(), columnsOf[columns_]).size;
              },
              [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) {
                  const Recap r = example(), best = beaten();
                  paint(d, place_, layout(place_, r, &best, k, shows(), columnsOf[columns_]), at, alpha, 0.7f, 1.f);
              }});
}

FightStats::~FightStats() {
    FightStats* expected = this;
    owner.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

std::array<bool, 8> FightStats::shows() const { return {showHits_, showCrystals_, showPops_, showCps_, showPing_, showItems_, showDealt_, headline_ == 1}; }

ImVec2 FightStats::spot(ImVec2 size) const {
    const float sc = ui::scale();
    const ImVec2 view = ImGui::GetIO().DisplaySize;
    const float y = where_ == 0 ? 26.f * sc : where_ == 1 ? view.y * 0.5f - size.y - 48.f * sc : view.y - size.y - 110.f * sc;
    return {std::floor((view.x - size.x) * 0.5f), std::floor(y)};
}

void FightStats::readSettings() {
    stay_ = std::clamp(setting("stay", 10), 3, 30);
    quiet_ = std::clamp(setting("quiet", 8), 3, 30);
    shortest_ = std::clamp(setting("shortest", 5), 0, 60);
    where_ = std::clamp(setting("place", 0), 0, int(std::size(places)) - 1);
    columns_ = std::clamp(setting("columns", 1), 0, int(std::size(columnsOf)) - 1);
    place_.load(settings());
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
    return place_.visible();
}

void FightStats::onEnable() {
    icons::needIcons(icons::FightStatsUse, true);
    input::countClicks(true);
    if (showDealt_) events::start();
}

void FightStats::onDisable() {
    icons::needIcons(icons::FightStatsUse, false);
    input::countClicks(false);
    std::scoped_lock g(lock_);
    active_ = pending_ = false;
    fighting_ = hasPending_ = false;
    showing_ = false;
}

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
    if (!showing_ || !place_.visible() || hud::editing()) return;
    double t = ImGui::GetTime() - shownAt_;
    float stay = float(stay_.load()), fade = 0.3f;
    if (t > stay + fade) {
        showing_ = false;
        return;
    }
    float in = std::clamp(float(t) / 0.16f, 0.f, 1.f);
    float alpha = in * std::clamp((stay + fade - float(t)) / fade, 0.f, 1.f);
    float left = 1.f - std::clamp(float(t) / stay, 0.f, 1.f);
    const float k = place_.scale();
    const Card c = layout(place_, card_, &best_, k, shows(), columnsOf[columns_]);
    float grow = 1.f;
    if (countUp_ && client::schemeChoice().motion) {
        float u = std::clamp((float(t) - 0.12f) / 0.7f, 0.f, 1.f);
        grow = 1.f - (1.f - u) * (1.f - u) * (1.f - u);
    }
    ImVec2 at = place_.at(c.size, spot(c.size));
    if (client::schemeChoice().motion) at.y -= std::round((1.f - in) * 10.f * k);
    // a card asked for from the menu shows above it
    ImDrawList* d = ui::menuOpen() ? ImGui::GetForegroundDrawList() : draw;
    const int from = d->VtxBuffer.Size;
    paint(d, place_, c, at, alpha, left, grow);
    hud::dim(d, from, place_.opacity);
}

// the launcher's picture: the card as the settings make it, coming up again and again
void FightStats::preview() {
    if (!scene::placed()) return;
    const scene::Canvas c = scene::canvas(0.f);
    scene::land(c.d, c.a, c.b, hud::side(this), 1.4f);
    const float t = scene::loop(7.f), wide = c.b.x - c.a.x, tall = c.b.y - c.a.y;
    const Recap r = example(), best = beaten();
    float k = c.unit * (scene::live() ? 1.f : 1.6f) * float(place_.size) / 100.f;
    Card card = layout(place_, r, &best, k, shows(), columnsOf[columns_]);
    const float fit = std::min({1.f, wide * 0.86f / card.size.x, tall * 0.86f / card.size.y});
    if (fit < 1.f) card = layout(place_, r, &best, k * fit, shows(), columnsOf[columns_]);
    const bool moves = client::schemeChoice().motion;
    const float in = moves ? scene::rise(t, 0.15f, 0.35f) : 1.f, out = moves ? 1.f - scene::rise(t, 6.6f, 6.9f) : 1.f, up = std::clamp((t - 0.3f) / 0.7f, 0.f, 1.f);
    const float grow = countUp_ && moves ? 1.f - (1.f - up) * (1.f - up) * (1.f - up) : 1.f;
    paint(c.d, place_, card, {std::round((c.a.x + c.b.x - card.size.x) * 0.5f), std::round((c.a.y + c.b.y - card.size.y) * 0.5f - (1.f - in) * 12.f * c.unit)}, in * out,
          1.f - std::clamp(t / 6.6f, 0.f, 1.f), grow);
}

void FightStats::sample() {
    const Recap r = example();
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

void FightStats::drawTop() {
    preview();
    if (!enabled()) onFrame(ImGui::GetForegroundDrawList());
    if (theme::button("Show a sample card")) sample();
    theme::gap();
}

void FightStats::drawText() {
    if (!place_.moved()) pick("Where", "place", places, where_);
    pick("Values in a row", "columns", columnCounts, columns_);
}

void FightStats::drawSettings() {
    theme::heading("Values");
    flag("Hits on players", showHits_, "hits");
    flag("Crystal hits", showCrystals_, "crystals");
    flag("Totems popped", showPops_, "pops");
    const bool found = settable(events::found());
    if (flag("Other players' pops", showDealt_, "dealt", found ? "Of players you hit in this fight, also with a crystal." : "Not available on this Minecraft version.", found) &&
        showDealt_ && enabled())
        events::start();
    flag("Top CPS", showCps_, "cps");
    flag("Ping", showPing_, "ping", "The ping shows while the Ping display is on.");
    flag("Items used", showItems_, "items");
    history();
}

void FightStats::drawRare() {
    number("Stays for", stay_, "stay", 3, 30, "%d s");
    number("Ends after", quiet_, "quiet", 3, 30, "%d s quiet");
    number("Shortest fight", shortest_, "shortest", 0, 60, "%d s", "Shorter fights, and fights with fewer than three hits and pops, get no card.");
    pick("Title", "headline", headlines, headline_);
    theme::tooltip("Verdict says who won the pops.");
    pick("Bests to beat", "bests", bestsFrom, bests_);
    theme::tooltip("Values that beat all fights before light up in your accent color.");
    flag("Count the numbers up", countUp_, "countUp");
}

static const i18n::Entry german[] = {
    {"A short summary after every fight.", "Kurze Übersicht nach jedem Kampf."},
    {"Fight over", "Kampf vorbei"},
    {"No totem lost", "Kein Totem verloren"},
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
    {"Values in a row", "Werte nebeneinander"},
    {"Stays for", "Bleibt"},
    {"%d s", "%d s"},
    {"Top", "Oben"},
    {"Middle", "Mitte"},
    {"Bottom", "Unten"},
    {"Hits on players", "Treffer auf Spieler"},
    {"Crystal hits", "Treffer auf Crystals"},
    {"Totems popped", "Gepoppte Totems"},
    {"Ping", "Ping"},
    {"Items used", "Verbrauchte Items"},
    {"Other players' pops", "Pops der Gegner"},
    {"Count the numbers up", "Zahlen hochzählen"},
    {"Title", "Titel"},
    {"Plain", "Schlicht"},
    {"Verdict", "Ergebnis"},
    {"Bests to beat", "Bestwerte zum Schlagen"},
    {"All time", "Insgesamt"},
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
    {"After every fight a card shows how it went: time, hits, crystals, popped totems, CPS, ping and the items it took. Your "
     "bests and the last 20 fights are kept.",
     "Nach jedem Kampf zeigt eine Karte, wie er lief: Dauer, Treffer, Crystals, gepoppte Totems, CPS, Ping und verbrauchte "
     "Items. Deine Bestwerte und die letzten 20 Kämpfe bleiben."},
    {"Values", "Werte"},
    {"Verdict says who won the pops.", "Ergebnis sagt, wer die Pops gewonnen hat."},
    {"The ping shows while the Ping display is on.", "Der Ping erscheint, solange die Ping-Anzeige an ist."},
    {"Of players you hit in this fight, also with a crystal.",
     "Von Spielern, die du in diesem Kampf getroffen hast, auch mit einem Crystal."},
    {"Values that beat all fights before light up in your accent color.",
     "Werte, die alle Kämpfe davor schlagen, leuchten in deiner Akzentfarbe."},
};
static const i18n::Table table(german);
