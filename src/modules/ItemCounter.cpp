#include "ItemCounter.hpp"
#include "Scene.hpp"
#include "ItemGlow.hpp"
#include "ItemIcons.hpp"
#include "core/Client.hpp"
#include "core/Config.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Equipment.hpp"
#include "game/Game.hpp"
#include "game/Inventory.hpp"
#include "game/World.hpp"
#include "hook/Input.hpp"
#include "ui/Hud.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <span>
#include <string>

namespace {

struct ItemInfo {
    const char* id;
    const char* label;
    const char* key;
    int icon;
    bool on;
    int warn;
    // what the HUD editor shows
    int sample;
};

constexpr ItemInfo items[ItemCounter::ItemCount] = {
    {"minecraft:end_crystal", "End Crystals", "crystal", ItemGlow::Crystal, true, 16, 64},
    {"minecraft:respawn_anchor", "Respawn Anchors", "anchor", ItemGlow::Anchor, true, 2, 8},
    {"minecraft:glowstone", "Glowstone", "glowstone", ItemGlow::Glowstone, true, 8, 32},
    {"minecraft:obsidian", "Obsidian", "obsidian", ItemGlow::Obsidian, true, 16, 128},
    {"minecraft:ender_pearl", "Ender Pearls", "pearl", ItemGlow::Pearl, true, 2, 16},
    {"minecraft:golden_apple", "Golden Apples", "gapple", ItemGlow::GoldenApple, true, 2, 12},
    {"minecraft:enchanted_golden_apple", "Enchanted Apples", "egapple", ItemGlow::EnchantedApple, false, 1, 2},
    {"minecraft:experience_bottle", "XP Bottles", "xp", ItemGlow::XpBottle, true, 16, 64},
    {"minecraft:arrow", "Arrows", "arrow", ItemGlow::Arrow, false, 16, 64},
    {"minecraft:firework_rocket", "Firework Rockets", "rocket", ItemGlow::Firework, false, 8, 16},
    {"minecraft:wind_charge", "Wind Charges", "wind", ItemGlow::WindCharge, false, 4, 8},
    {"minecraft:web", "Cobwebs", "web", ItemGlow::Cobweb, false, 4, 6},
};

constexpr theme::Swatch swatches[] = {
    {"White", 0xFFFFFF}, {"Pink", 0xF28DB2}, {"Bubblegum", 0xFF6FB5}, {"Purple", 0xB79CFF},
    {"Gold", 0xFFD27A},  {"Mint", 0x7FE8C3}, {"Sky", 0x7CC8FF},
};
constexpr int swatchCount = int(std::size(swatches));

constexpr theme::Swatch lowSwatches[] = {{"Red", 0xFF5A6E}, {"Orange", 0xFF9F5A}, {"Gold", 0xFFD27A}, {"White", 0xFFFFFF}};
constexpr int lowCount = int(std::size(lowSwatches));

constexpr const char* styleNames[] = {"One box", "Tiles", "No box"};
constexpr const char* layoutNames[] = {"Row", "Column"};
constexpr const char* showNames[] = {"Always", "Holding one", "In fights", "Running low"};

// the inventory is read once per tick; older than this means no tick came, so the player left the world
constexpr ULONGLONG staleMs = 1500;

enum Mode { FromGame, Demo, Editor };

float approach(float from, float to, float step) { return from < to ? std::min(to, from + step) : std::max(to, from - step); }

float ease(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

ImU32 blend(ImU32 a, ImU32 b, float t) {
    ImVec4 x = ImGui::ColorConvertU32ToFloat4(a), y = ImGui::ColorConvertU32ToFloat4(b);
    t = std::clamp(t, 0.f, 1.f);
    return ImGui::ColorConvertFloat4ToU32({x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t, x.w + (y.w - x.w) * t});
}

ImVec2 textSize(ImFont* f, float size, const char* s) { return f->CalcTextSizeA(size, FLT_MAX, 0.f, s); }

int digits(int n) {
    int d = 1;
    for (n = std::max(n, 0); n >= 10; n /= 10) d++;
    return d;
}

struct Metrics {
    look::Type value, name, small;
    float icon, padX, padY, gap, iconGap, nameGap, tile, tileIcon, line;
};

Metrics metrics(const look::Look& l, float k, int style, int layout, int spacing, float iconMul, float numMul, float textMul) {
    Metrics m{look::figures(l, 17.f * k * l.grown * numMul), look::words(l, 12.5f * k * l.grown * textMul), look::figures(l, 13.f * k * l.grown * numMul)};
    const float gap = float(spacing) * k, room = float(l.room) / 100.f;
    const bool boxed = style == ItemCounter::Pill && l.boxAlpha > 0, across = layout == ItemCounter::Row;
    m.icon = std::round(20.f * k * iconMul);
    m.padX = boxed ? std::round(11.f * k * room) : 0.f;
    m.padY = boxed ? std::round((across ? 7.f : 10.f) * k * room) : 0.f;
    m.gap = std::round(style == ItemCounter::Tiles ? gap * 0.5f : across ? gap * 1.2f : gap * 0.6f);
    m.iconGap = std::round(6.f * k);
    m.nameGap = std::round(9.f * k);
    m.tile = std::round(36.f * k);
    m.tileIcon = std::round(std::min(22.f * iconMul, 32.f) * k);
    m.line = std::max(m.icon, std::ceil(std::max(m.value.base - m.value.top, m.name.base - m.name.top)));
    return m;
}

struct Extent {
    float w, h, num, name;
};

// Digits keep the width of the count's length, so a count that ticks down does not shake the row.
float numberWidth(const Metrics& m, int count, int least = 2) {
    static const char zeros[] = "00000";
    int n = std::clamp(digits(count), least, 5);
    return look::width(m.value, zeros + (5 - n));
}

// The game's own icon, from the player's texture pack or else the vanilla pack in the game folder. If neither can be
// read, an empty inventory slot stands in, never a made-up symbol.
void drawIcon(ImDrawList* d, int item, ImVec2 a, float side, float alpha) {
    if (ImTextureID tex = icons::texture(items[item].icon)) {
        theme::pixelImage(d, tex, a, {a.x + side, a.y + side}, alpha);
        return;
    }
    float px = std::max(1.f, std::round(side / 16.f));
    ImVec2 b{a.x + side, a.y + side};
    d->AddRectFilled(a, b, theme::rgba(0x8B8B8B, 0.5f * alpha));
    d->AddRectFilled(a, {b.x - px, a.y + px}, theme::rgba(0x373737, 0.9f * alpha));
    d->AddRectFilled({a.x, a.y + px}, {a.x + px, b.y - px}, theme::rgba(0x373737, 0.9f * alpha));
    d->AddRectFilled({a.x + px, b.y - px}, b, theme::rgba(0xFFFFFF, 0.55f * alpha));
    d->AddRectFilled({b.x - px, a.y + px}, {b.x, b.y - px}, theme::rgba(0xFFFFFF, 0.55f * alpha));
}

bool textured(int item) { return icons::texture(items[item].icon) != 0; }

}

ItemCounter::ItemCounter()
    : Module("Item Counter",
             "Counts your crystals, anchors, pearls, golden apples and more, hotbar, inventory and offhand together. A count "
             "changes color when it runs low.") {
    present("Item Counter", "Crystal", "counter", "How much you have left.");
    for (auto& c : counts_) c = -1;
    world::onTick([this](uintptr_t player) { tick(player); }, "Item Counter tick");
    game::onAttack([this](const game::Ref&) { fight_ = GetTickCount64(); });
    hud::add({this, &place_,
              [this](float k) {
                  Cell cells[ItemCount];
                  int n = sample(cells, Editor);
                  return measure(cells, n, k);
              },
              [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) {
                  Cell cells[ItemCount];
                  int n = sample(cells, Editor);
                  paint(d, at, k, alpha, cells, n);
              }});
}

void ItemCounter::readSettings() {
    auto& s = settings();
    for (int i = 0; i < ItemCount; i++) {
        auto it = s.find(items[i].key);
        bool stored = it != s.end() && it->is_object();
        if (it != s.end() && !stored) s.erase(it);
        on_[size_t(i)] = stored ? config::read(*it, "on", items[i].on) : items[i].on;
        warn_[size_t(i)] = std::clamp(stored ? config::read(*it, "warn", items[i].warn) : items[i].warn, 0, 64);
    }
    // the saved order first, then any item it doesn't name yet
    int n = 0;
    bool used[ItemCount]{};
    if (auto it = s.find("order"); it != s.end() && it->is_array()) {
        for (auto& key : *it) {
            if (!key.is_string()) continue;
            for (int i = 0; i < ItemCount && n < ItemCount; i++)
                if (!used[i] && key.get<std::string>() == items[i].key) {
                    used[i] = true;
                    order_[size_t(n++)] = i;
                }
        }
    }
    for (int i = 0; i < ItemCount; i++)
        if (!used[i]) order_[size_t(n++)] = i;
    style_ = std::clamp(config::read(s, "style", int(Pill)), 0, 2);
    layout_ = std::clamp(config::read(s, "layout", int(Column)), 0, 1);
    spacing_ = std::clamp(config::read(s, "spacing", 10), 0, 30);
    color_ = std::clamp(config::read(s, "color", 0), 0, swatchCount);
    own_.load(s, "colorCustom");
    show_ = std::clamp(config::read(s, "show", int(Always)), 0, 3);
    stay_ = std::clamp(config::read(s, "stay", 15), 5, 60);
    names_ = config::read(s, "names", false);
    hideEmpty_ = config::read(s, "hideEmpty", false);
    warnLow_ = config::read(s, "warn", true);
    pulse_ = config::read(s, "pulse", true);
    iconSize_ = std::clamp(config::read(s, "iconSize", 100), 60, 160);
    lowColor_ = std::clamp(config::read(s, "lowColor", 0), 0, lowCount);
    lowOwn_.load(s, "lowColorCustom");
    animate_ = config::read(s, "animate", true);
    deltas_ = config::read(s, "deltas", false);
    place_.load(s);
}

unsigned ItemCounter::lowRgb() const { return lowColor_ < lowCount ? lowSwatches[lowColor_].rgb : lowOwn_.rgb(); }

unsigned ItemCounter::numberRgb() const { return color_ < swatchCount ? swatches[color_].rgb : own_.rgb(); }

void ItemCounter::save() {
    auto& s = settings();
    for (int i = 0; i < ItemCount; i++) s[items[i].key] = {{"on", on_[size_t(i)]}, {"warn", warn_[size_t(i)]}};
    auto order = nlohmann::json::array();
    for (int i : order_) order.push_back(items[i].key);
    s["order"] = order;
    s["style"] = style_;
    s["layout"] = layout_;
    s["spacing"] = spacing_;
    s["color"] = color_;
    if (color_ == swatchCount) own_.store(s, "colorCustom");
    s["show"] = show_;
    s["stay"] = stay_;
    s["names"] = names_;
    s["hideEmpty"] = hideEmpty_;
    s["warn"] = warnLow_;
    s["pulse"] = pulse_;
    s["iconSize"] = iconSize_;
    s["lowColor"] = lowColor_;
    if (lowColor_ == lowCount) lowOwn_.store(s, "lowColorCustom");
    s["animate"] = animate_;
    s["deltas"] = deltas_;
    place_.store(s);
    saved();
}

// the slots only need the tick hook; the layout itself is searched for in game and checked
bool ItemCounter::available() const { return world::hooked() && !inv::broken(); }

void ItemCounter::onEnable() { icons::needIcons(icons::ItemCounterUse, true); }

void ItemCounter::onDisable() {
    icons::needIcons(icons::ItemCounterUse, false);
    for (auto& c : counts_) c = -1;
    held_ = -1;
    seen_ = 0;
    alpha_ = 0.f;
    for (auto& l : live_) l = {};
}

int ItemCounter::kindOf(uintptr_t item) {
    std::string id = equip::itemId(item);
    if (id.empty()) return -1;
    for (int k = 0; k < ItemCount; k++)
        if (id == items[k].id) return k;
    return -1;
}

// Game thread, once per tick: 36 slots and the offhand. The kind of each slot's Item* is kept, so a tick where
// nothing moved reads two pointers and a byte per slot.
void ItemCounter::tick(uintptr_t player) {
    if (!enabled() || client::unloading()) return;
    game::Ref self = equip::refOf(player);
    equip::ready(self);
    // the game's own main-hand stack proves the layout, so it is only asked for while the layout is unknown
    uintptr_t held = inv::ready() ? 0 : world::carriedItem(player);
    inv::Slots slots;
    if (!inv::slots(player, held, slots)) {
        searching_ = !inv::broken();
        return;
    }
    searching_ = false;
    // see inv::Tally::read: the same addresses can come back in the next world
    const ULONGLONG now = GetTickCount64();
    if (player != memoPlayer_ || now - memoAt_ > 1000) {
        memoItem_.fill(0);
        memoKind_.fill(-1);
        memoPlayer_ = player;
    }
    memoAt_ = now;
    std::array<int, ItemCount> sum{};
    bool unknown = false;
    auto add = [&](int slot, uintptr_t stack) {
        uintptr_t item = inv::item(stack);
        if (!item) {
            memoItem_[size_t(slot)] = 0;
            return -1;
        }
        if (memoItem_[size_t(slot)] != item) {
            memoItem_[size_t(slot)] = item;
            memoKind_[size_t(slot)] = kindOf(item);
        }
        int kind = memoKind_[size_t(slot)];
        if (kind < 0) return kind;
        int c = inv::count(stack);
        if (c < 0) unknown = true;
        else sum[size_t(kind)] += c;
        return kind;
    };
    int heldKind = -1;
    for (int i = 0; i < inv::slotCount; i++) {
        int kind = add(i, slots.first + uintptr_t(i) * uintptr_t(slots.stride));
        if (i == slots.selected) heldKind = kind;
    }
    if (uintptr_t offhand = equip::offhandStack(self)) add(inv::slotCount, offhand);
    // without the count field the numbers would be wrong, so nothing shows until it is known
    if (unknown) return;
    bool used = false;
    for (int k = 0; k < ItemCount; k++) {
        int old = counts_[size_t(k)].exchange(sum[size_t(k)], std::memory_order_relaxed);
        used |= old > 0 && sum[size_t(k)] < old;
    }
    if (used) fight_ = now;
    held_ = heldKind;
    seen_ = now;
    if (!countLogged_) {
        countLogged_ = true;
        logger::info("item counter: counting the inventory");
    }
}

bool ItemCounter::fresh() const { return GetTickCount64() - seen_.load(std::memory_order_relaxed) < staleMs; }

bool ItemCounter::low(int item, int count) const { return warnLow_ && count >= 0 && count <= warn_[size_t(item)]; }

bool ItemCounter::listed(int item, int count) const { return on_[size_t(item)] && count >= 0 && (!hideEmpty_ || count > 0); }

bool ItemCounter::wanted() const {
    if (!fresh() || !place_.visible()) return false;
    bool any = false, short_ = false;
    for (int i = 0; i < ItemCount; i++) {
        int c = counts_[size_t(i)].load(std::memory_order_relaxed);
        if (!listed(i, c)) continue;
        any = true;
        short_ |= low(i, c);
    }
    if (!any) return false;
    switch (show_) {
    case Holding: {
        int h = held_.load(std::memory_order_relaxed);
        return h >= 0 && on_[size_t(h)];
    }
    case Fights: return GetTickCount64() - fight_.load(std::memory_order_relaxed) < ULONGLONG(stay_) * 1000;
    case Low: return short_;
    default: return true;
    }
}

bool ItemCounter::draws() const { return alpha_ > 0.f || wanted(); }

ImVec2 ItemCounter::spot(ImVec2 size) const {
    auto& io = ImGui::GetIO();
    return {look::margin(), std::floor(io.DisplaySize.y * 0.56f - size.y * 0.5f)};
}

ImVec2 ItemCounter::measure(const Cell* cells, int n, float k) const {
    const Metrics m = metrics(place_.face(), k, style_, layout_, spacing_, float(iconSize_) / 100.f, place_.numberMul(), place_.textMul());
    float num = 0.f, name = 0.f;
    for (int i = 0; i < n; i++) {
        num = std::max(num, numberWidth(m, cells[i].count));
        if (names_) name = std::max(name, look::width(m.name, i18n::tr(items[cells[i].item].label)));
    }
    float along = 0.f, across = 0.f, weight = 0.f;
    for (int i = 0; i < n; i++) {
        const Cell& c = cells[i];
        const float s = ease(c.shown);
        float w, h;
        if (style_ == Tiles) {
            w = m.tile + (names_ && layout_ == Column ? m.nameGap + name : 0.f);
            h = m.tile;
        } else {
            const float myNum = layout_ == Column ? num : numberWidth(m, c.count, 1);
            const float myName = !names_ ? 0.f : layout_ == Column ? name : look::width(m.name, i18n::tr(items[c.item].label));
            w = m.icon + m.iconGap + myNum + (names_ ? m.nameGap + myName : 0.f);
            h = m.line;
        }
        along += (layout_ == Row ? w : h) * s;
        across = std::max(across, layout_ == Row ? h : w);
        weight += s;
    }
    along += m.gap * std::max(0.f, weight - 1.f);
    if (n == 0) across = m.icon;
    const ImVec2 size = layout_ == Row ? ImVec2{along, across} : ImVec2{across, along};
    return {std::round(size.x + m.padX * 2.f), std::round(size.y + m.padY * 2.f)};
}

void ItemCounter::paint(ImDrawList* d, ImVec2 at, float k, float alpha, const Cell* cells, int n) const {
    const look::Look& l = place_.face();
    const Metrics m = metrics(l, k, style_, layout_, spacing_, float(iconSize_) / 100.f, place_.numberMul(), place_.textMul());
    const ImVec2 size = measure(cells, n, k);
    const float a = ease(alpha), t = float(ImGui::GetTime());
    const bool tiles = style_ == Tiles, boxed = style_ == Pill && l.boxAlpha > 0, right = at.x + size.x * 0.5f > hud::middle().x;
    float num = 0.f;
    for (int i = 0; i < n; i++) num = std::max(num, numberWidth(m, cells[i].count));
    if (style_ == Pill) {
        look::Box box{at, at + size};
        box.round = 1.2f;
        box.right = right;
        look::box(d, l, box, k, a);
    }

    struct Placed {
        ImVec2 box, icon;
        float w, h, side, alpha;
        bool low;
    } placed[ItemCount];
    float cursor = layout_ == Row ? at.x + m.padX : at.y + m.padY;
    for (int i = 0; i < n; i++) {
        const Cell& c = cells[i];
        const float s = ease(c.shown), h = tiles ? m.tile : m.line, w = tiles ? m.tile : m.icon + m.iconGap + (layout_ == Column ? num : numberWidth(m, c.count, 1));
        const ImVec2 box = layout_ == Row ? ImVec2{std::round(cursor), std::round(at.y + (size.y - h) * 0.5f)} : ImVec2{std::round(at.x + m.padX), std::round(cursor)};
        const float side = tiles ? m.tileIcon : m.icon;
        const ImVec2 icon = tiles ? ImVec2{box.x + std::round((m.tile - side) * 0.5f), box.y + std::round((m.tile - side) * 0.5f - 2.f * k)} : ImVec2{box.x, box.y + std::round((h - side) * 0.5f)};
        placed[i] = {box, icon, w, h, side, a * s, low(c.item, c.count)};
        float extent = layout_ == Row ? w : h;
        if (layout_ == Row && names_ && !tiles) extent += m.nameGap + look::width(m.name, i18n::tr(items[c.item].label));
        cursor += (extent + m.gap) * s;
    }

    for (int i = 0; i < n; i++) {
        const Placed& p = placed[i];
        if (p.alpha <= 0.f) continue;
        if (tiles) {
            look::Box box{p.box, {p.box.x + m.tile, p.box.y + m.tile}};
            box.right = right;
            if (p.low) box.tone = theme::rgba(lowRgb(), 1.f);
            look::box(d, l, box, k, p.alpha);
        } else if (l.tiles && boxed) {
            const ImVec2 rim{std::round(2.f * k), std::round(2.f * k)};
            look::slot(d, l, p.icon - rim, p.icon + ImVec2{p.side, p.side} + rim, k, p.alpha);
        }
        if (!textured(cells[i].item)) drawIcon(d, cells[i].item, p.icon, p.side, (cells[i].count > 0 ? 1.f : 0.45f) * p.alpha);
    }
    auto& pio = ImGui::GetPlatformIO();
    if (pio.DrawCallback_SetSamplerNearest) d->AddCallback(pio.DrawCallback_SetSamplerNearest, nullptr);
    for (int i = 0; i < n; i++) {
        const Placed& p = placed[i];
        if (p.alpha > 0.f && textured(cells[i].item)) drawIcon(d, cells[i].item, p.icon, p.side, (cells[i].count > 0 ? 1.f : 0.45f) * p.alpha);
    }
    if (pio.DrawCallback_SetSamplerLinear) d->AddCallback(pio.DrawCallback_SetSamplerLinear, nullptr);

    look::Look count = l;
    if (tiles && count.textShadow == look::NoShadow) count.textShadow = look::HardShadow;
    const ImU32 soft = look::quiet(l, boxed);
    for (int i = 0; i < n; i++) {
        const Cell& c = cells[i];
        const Placed& p = placed[i];
        if (p.alpha <= 0.f) continue;
        const ImU32 plain = color_ == 0 ? look::ink(l, boxed) : look::legible(l, boxed, theme::rgba(numberRgb(), 1.f));
        ImU32 ink = c.count == 0 ? soft : plain;
        if (p.low) ink = blend(plain, look::legible(l, boxed, theme::rgba(lowRgb(), 1.f)), 0.55f + 0.45f * (pulse_ ? 0.5f + 0.5f * std::sin(t * 5.5f) : 1.f));
        if (c.flash > 0.f) ink = blend(ink, look::legible(l, boxed, theme::accent(1.f)), c.flash);
        else if (c.flash < 0.f) ink = blend(ink, look::legible(l, boxed, theme::bad(1.f)), -c.flash * 0.8f);
        const std::string label = std::to_string(c.count);
        const look::Type& type = tiles ? m.small : m.value;
        look::Type now = type;
        const float grow = 1.f + 0.24f * ease(c.bump), wide = look::width(type, label);
        now.size *= grow;
        now.top *= grow;
        now.base *= grow;
        const float middle = tiles ? p.box.y + m.tile - (type.base - type.top) * 0.5f - std::round(4.f * k) : p.box.y + p.h * 0.5f;
        const float x = tiles ? p.box.x + m.tile - wide - std::round(4.f * k) : p.box.x + m.icon + m.iconGap;
        const float shift = layout_ == Column && !tiles ? 0.f : wide * (grow - 1.f) * 0.5f;
        look::put(d, count, now, {x - shift, middle}, ink, label, k, p.alpha);

        if (names_ && (!tiles || layout_ == Column)) {
            const float after = tiles ? p.box.x + m.tile + m.nameGap : p.box.x + m.icon + m.iconGap + (layout_ == Column ? num : numberWidth(m, c.count, 1)) + m.nameGap;
            look::put(d, l, m.name, {after, p.box.y + p.h * 0.5f}, look::names(l, boxed), i18n::tr(items[c.item].label), k, p.alpha);
        }
        if (c.delta == 0 || c.deltaAge >= 1.f) continue;
        const std::string change = c.delta > 0 ? "+" + std::to_string(c.delta) : "-" + std::to_string(-c.delta);
        const float fade = (1.f - c.deltaAge) * (1.f - c.deltaAge) * p.alpha, rise = std::round(14.f * k * ease(c.deltaAge));
        look::put(d, count, m.small, {x + (wide - look::width(m.small, change)) * 0.5f, middle - (type.base - type.top) - std::round(4.f * k) - rise}, look::legible(l, boxed, c.delta > 0 ? theme::accent(1.f) : theme::bad(1.f)), change, k, fade);
    }
}

int ItemCounter::sample(Cell* out, int mode) const {
    // the menu's preview outside a world: the crystals tick down to show the warning and the animations
    float t = float(ImGui::GetTime());
    int step = int(t / 0.55f);
    float frac = t / 0.55f - float(step);
    int n = 0;
    for (int pos = 0; pos < ItemCount; pos++) {
        int i = order_[size_t(pos)];
        Cell c;
        c.item = i;
        if (mode == FromGame) {
            const Live& l = live_[size_t(i)];
            if (l.shown <= 0.f || l.last < 0) continue;
            c.count = l.last;
            c.shown = l.shown;
            c.bump = l.bump;
            c.flash = l.flash;
            c.delta = l.delta;
            c.deltaAge = l.deltaAge;
        } else {
            if (!on_[size_t(i)]) continue;
            c.count = items[i].sample;
            if (mode == Demo && i == 0) {
                c.count = 64 - step % 60;
                if (animate_) {
                    c.bump = std::max(0.f, 1.f - frac / 0.6f);
                    c.flash = -c.bump;
                }
                if (deltas_) {
                    c.delta = -1;
                    c.deltaAge = std::min(1.f, frac * 0.55f / 0.9f);
                }
            }
            if (hideEmpty_ && c.count == 0) continue;
        }
        out[n++] = c;
    }
    return n;
}

void ItemCounter::onFrame(ImDrawList* draw) {
    float dt = ImGui::GetIO().DeltaTime;
    bool want = wanted();
    bool appearing = alpha_ <= 0.f;
    // a Minecraft screen hides it and gives it back at once, like the other displays; a paused world counts again
    // some frames later
    const bool away = !place_.visible();
    if (std::exchange(away_, away) && !away) backAt_ = ImGui::GetTime();
    if (away) alpha_ = 0.f;
    else if (want && ImGui::GetTime() - backAt_ < 0.4) alpha_ = 1.f;
    else alpha_ = approach(alpha_, want ? 1.f : 0.f, dt / 0.16f);
    bool stale = !fresh();
    for (int i = 0; i < ItemCount; i++) {
        Live& l = live_[size_t(i)];
        int c = counts_[size_t(i)].load(std::memory_order_relaxed);
        if (stale) c = -1;
        bool show = listed(i, c);
        // a display that fades in as a whole doesn't also slide its entries in
        l.shown = appearing ? (show ? 1.f : 0.f) : approach(l.shown, show ? 1.f : 0.f, dt / 0.18f);
        if (c >= 0 && l.last >= 0 && c != l.last && !appearing) {
            if (animate_) {
                l.bump = 1.f;
                l.flash = c > l.last ? 1.f : -1.f;
            }
            // moving stacks around in a game screen is not using them up
            if (deltas_ && !input::gameScreen()) {
                int change = c - l.last;
                l.delta = l.deltaAge < 0.6f && (l.delta > 0) == (change > 0) ? l.delta + change : change;
                l.deltaAge = 0.f;
            }
        }
        if (c >= 0) l.last = c;
        else if (stale) l.last = -1;
        l.bump = approach(l.bump, 0.f, dt / 0.35f);
        l.flash = approach(l.flash, 0.f, dt / 0.55f);
        l.deltaAge = std::min(1.f, l.deltaAge + dt / 0.9f);
    }
    if (alpha_ <= 0.f) return;
    Cell cells[ItemCount];
    int n = sample(cells, FromGame);
    if (n == 0) return;
    float k = place_.scale();
    ImVec2 size = measure(cells, n, k);
    int from = draw->VtxBuffer.Size;
    paint(draw, place_.at(size, spot(size)), k, alpha_, cells, n);
    hud::dim(draw, from, place_.opacity);
}

void ItemCounter::preview() {
    Cell cells[ItemCount];
    int n = fresh() ? sample(cells, FromGame) : 0;
    if (n == 0) n = sample(cells, Demo);
    const scene::Canvas c = scene::canvas(0.f);
    const float sc = c.unit, w = c.b.x - c.a.x, h = c.b.y - c.a.y;
    const float pad = std::round(h * 0.09f);
    float k = sc * (scene::live() ? 1.f : 1.35f) * float(place_.size) / 100.f;
    ImVec2 box = measure(cells, n, k);
    if (box.x > 0.f && box.y > 0.f) k *= std::min({1.f, (w - pad * 2.f) / box.x, (h - pad * 2.f) / box.y});
    box = measure(cells, n, k);
    const ImVec2 to = scene::live() ? ImVec2{0.5f, 0.5f} : hud::side(this);
    if (c.seen) scene::land(c.d, c.a, c.b, to, 1.4f);
    if (c.seen && n > 0) {
        int from = c.d->VtxBuffer.Size;
        paint(c.d, {std::floor(c.a.x + pad + (w - pad * 2.f - box.x) * to.x), std::floor(c.a.y + pad + (h - pad * 2.f - box.y) * to.y)}, k, 1.f, cells, n);
        hud::dim(c.d, from, place_.opacity);
    } else if (c.seen) {
        const char* none = i18n::tr("Turn on at least one item below.");
        ImVec2 t = textSize(theme::regular(), 13.f * sc, none);
        c.d->AddText(theme::regular(), 13.f * sc, {std::round(c.a.x + (w - t.x) * 0.5f), std::round(c.a.y + (h - t.y) * 0.5f)}, theme::text(1.f), none);
    }
}

bool ItemCounter::arrow(const char* id, bool up, bool usable) {
    float sc = ui::scale();
    float side = std::round(20.f * sc);
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool pressed = ImGui::InvisibleButton(id, {side, side}) && usable;
    bool hover = usable && ImGui::IsItemHovered();
    ImDrawList* d = ImGui::GetWindowDrawList();
    if (hover) d->AddRectFilled(p, {p.x + side, p.y + side}, theme::accent(0.12f), theme::corner());
    ImVec2 c{p.x + side * 0.5f, p.y + side * 0.5f};
    float w = 4.5f * sc, h = 2.4f * sc, dir = up ? -1.f : 1.f;
    ImU32 col = !usable ? theme::muted(0.22f) : hover ? theme::accent(1.f) : theme::muted(0.85f);
    d->AddLine({c.x - w, c.y - dir * h}, {c.x, c.y + dir * h}, col, 1.6f * sc);
    d->AddLine({c.x, c.y + dir * h}, {c.x + w, c.y - dir * h}, col, 1.6f * sc);
    return pressed;
}

void ItemCounter::itemRow(int pos) {
    float sc = ui::scale();
    int i = order_[size_t(pos)];
    bool on = on_[size_t(i)];
    ImDrawList* d = ImGui::GetWindowDrawList();
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = std::round(28.f * sc), side = std::round(18.f * sc), arrowW = std::round(20.f * sc), toggleW = std::round(34.f * sc);
    float controls = toggleW + arrowW * 2.f + std::round(10.f * sc);
    ImGui::PushID(items[i].key);
    if (textured(i)) theme::pixelImage(d, icons::texture(items[i].icon), {p.x, p.y + std::round((h - side) * 0.5f)},
                                       {p.x + side, p.y + std::round((h - side) * 0.5f) + side}, on ? 1.f : 0.45f);
    else drawIcon(d, i, {p.x, p.y + std::round((h - side) * 0.5f)}, side, on ? 1.f : 0.45f);
    float size = 14.f * sc;
    const char* label = i18n::tr(items[i].label);
    ImVec2 ls = textSize(theme::regular(), size, label);
    float x = p.x + side + std::round(10.f * sc);
    d->AddText(theme::regular(), size, {x, std::round(p.y + (h - ls.y) * 0.5f)}, theme::text(on ? 0.95f : 0.55f), label);
    int have = fresh() ? counts_[size_t(i)].load(std::memory_order_relaxed) : -1;
    std::string note;
    if (have >= 0) note = std::to_string(have);
    if (on && warnLow_) note += (note.empty() ? "" : "  ·  ") + i18n::fmt("warn at {}", warn_[size_t(i)]);
    if (!note.empty()) {
        float ns = 12.5f * sc;
        ImVec2 nt = textSize(theme::regular(), ns, note.c_str());
        float nx = x + ls.x + std::round(10.f * sc);
        if (nx + nt.x < p.x + width - controls) d->AddText(theme::regular(), ns, {nx, std::round(p.y + (h - nt.y) * 0.5f)}, theme::muted(0.8f), note.c_str());
    }
    // the label opens the item's own warning slider
    ImGui::SetCursorScreenPos(p);
    if (ImGui::InvisibleButton("open", {std::max(1.f, width - controls), h}) && on && warnLow_) open_ = open_ == i ? -1 : i;
    float right = p.x + width;
    ImGui::SetCursorScreenPos({right - toggleW - std::round(8.f * sc) - arrowW * 2.f, p.y + std::round((h - arrowW) * 0.5f)});
    if (arrow("up", true, pos > 0)) {
        std::swap(order_[size_t(pos)], order_[size_t(pos - 1)]);
        save();
    }
    ImGui::SetCursorScreenPos({right - toggleW - std::round(8.f * sc) - arrowW, p.y + std::round((h - arrowW) * 0.5f)});
    if (arrow("down", false, pos < ItemCount - 1)) {
        std::swap(order_[size_t(pos)], order_[size_t(pos + 1)]);
        save();
    }
    ImGui::SetCursorScreenPos({right - toggleW, p.y + std::round((h - 18.f * sc) * 0.5f)});
    if (theme::toggle("on", on, true)) {
        on_[size_t(i)] = !on;
        save();
    }
    ImGui::SetCursorScreenPos({p.x, p.y + h});
    ImGui::Dummy({width, 1.f});
    if (open_ == i && on_[size_t(i)] && warnLow_) {
        int warn = warn_[size_t(i)];
        if (theme::slider("Warn at", &warn, 0, 64, "%d")) {
            warn_[size_t(i)] = warn;
            save();
        }
        theme::tooltip("The count changes color at this number and below. 0 only warns when it's gone.");
        theme::gap(4.f);
    }
    ImGui::PopID();
}

bool ItemCounter::choice(const char* label, const char* id, std::span<const char* const> names, int& value) {
    if (label) theme::name(label);
    const bool changed = theme::chips(id, names, value);
    theme::gap();
    if (changed) save();
    return changed;
}

bool ItemCounter::tick(const char* label, bool& value, bool usable) {
    if (!theme::toggleRow(label, value, usable)) return false;
    value = !value;
    save();
    return true;
}

void ItemCounter::drawTop() {
    if (!scene::placed()) return;
    preview();
    theme::gap();
}

void ItemCounter::drawText() {
    choice("Arrangement", "layout", layoutNames, layout_);
    choice("Box", "style", styleNames, style_);
    if (hud::slider(place_, "Icon size", &iconSize_, 60, 160, "%d %%")) save();
    if (hud::slider(place_, "Spacing", &spacing_, 0, 30, "%d px")) save();
    theme::heading("Items");
    for (int pos = 0; pos < ItemCount; pos++) itemRow(pos);
    static constexpr const char* orders[] = {"The arrows change the order.", "The arrows change the order. Click an item to set where its warning starts."};
    theme::hintOf(orders, warnLow_);
    bool packIcons = true;
    for (int i = 0; i < ItemCount; i++) packIcons &= !on_[size_t(i)] || icons::fromPack(items[i].icon);
    if (!packIcons) theme::hint("Icons come from your texture pack once the item has been in a slot on screen; until then the game's own.");
    theme::heading("Text");
    tick("Item names", names_);
    theme::name("Number color");
    auto shown = std::to_array(swatches);
    shown[0] = look::plain(place_.face(), style_ == Pill && place_.face().boxAlpha > 0);
    if (theme::ownSwatches("color", shown, color_, own_)) save();
    theme::gap();
}

void ItemCounter::drawSettings() {
    theme::heading("When it shows");
    choice(nullptr, "show", showNames, show_);
    if (show_ == Fights) {
        theme::hint("From your first hit or used item until a moment after the fight.");
        if (theme::slider("Stays after a fight", &stay_, 5, 60, i18n::tr("%d s"))) save();
    }
    tick("Hide items you don't have", hideEmpty_);

    theme::heading("Running low");
    tick("Warn when running low", warnLow_);
    if (warnLow_) {
        theme::name("Warning color");
        if (theme::ownSwatches("lowColor", lowSwatches, lowColor_, lowOwn_)) save();
        theme::gap();
        tick("Pulse", pulse_);
    }
    const char* state = inv::broken() ? "not found on this version" : !enabled() ? "starts when the module is on" : searching_ ? "looking for it" : fresh() ? "read every tick" : "waiting for a world";
    theme::live("Your inventory", i18n::tr(state));
}

void ItemCounter::drawRare() {
    tick("Animate changes", animate_);
    tick("Show + and - on change", deltas_);
}

static const i18n::Entry german[] = {
    {"How much you have left.", "Was du noch dabei hast."},
    {"End Crystals", "End-Crystals"},
    {"Respawn Anchors", "Anker"},
    {"Glowstone", "Glowstone"},
    {"Obsidian", "Obsidian"},
    {"Ender Pearls", "Enderperlen"},
    {"Golden Apples", "Goldene Äpfel"},
    {"Enchanted Apples", "Verzauberte Äpfel"},
    {"XP Bottles", "XP-Flaschen"},
    {"Arrows", "Pfeile"},
    {"Firework Rockets", "Feuerwerksraketen"},
    {"Wind Charges", "Windkugeln"},
    {"Cobwebs", "Spinnweben"},
    {"One box", "Eine Box"},
    {"Tiles", "Kacheln"},
    {"No box", "Ohne Box"},
    {"Row", "Zeile"},
    {"Column", "Spalte"},
    {"Always", "Immer"},
    {"Holding one", "In der Hand"},
    {"In fights", "Im Kampf"},
    {"Running low", "Wenn knapp"},
    {"Spacing", "Abstand"},
    {"Item names", "Item-Namen"},
    {"Hide items you don't have", "Items ausblenden, die du nicht hast"},
    {"Number color", "Zahlenfarbe"},
    {"White", "Weiß"},
    {"Pink", "Rosa"},
    {"Bubblegum", "Kaugummi"},
    {"Purple", "Lila"},
    {"Gold", "Gold"},
    {"Mint", "Minze"},
    {"Sky", "Himmel"},
    {"When it shows", "Wann es erscheint"},
    {"From your first hit or used item until a moment after the fight.",
     "Ab deinem ersten Schlag oder verbrauchten Item bis kurz nach dem Kampf."},
    {"Stays after a fight", "Bleibt nach dem Kampf"},
    {"%d s", "%d s"},
    {"Warn when running low", "Warnen, wenn es knapp wird"},
    {"Pulse", "Pulsieren"},
    {"Animate changes", "Änderungen animieren"},
    {"Show + and - on change", "+ und - bei Änderung zeigen"},
    {"Items", "Items"},
    {"warn at {}", "Warnung bei {}"},
    {"Warn at", "Warnen bei"},
    {"Your inventory", "Dein Inventar"},
    {"not found on this version", "auf dieser Version nicht gefunden"},
    {"starts when the module is on", "startet, sobald das Modul an ist"},
    {"looking for it", "wird gesucht"},
    {"read every tick", "wird jeden Tick gelesen"},
    {"waiting for a world", "wartet auf eine Welt"},
    {"Turn on at least one item below.", "Schalte unten mindestens ein Item an."},
    {"Icons come from your texture pack once the item has been in a slot on screen; until then the game's own.",
     "Die Icons kommen aus deinem Texturenpaket, sobald das Item einmal in einem Slot zu sehen war, bis dahin die des Spiels."},
    {"Counts your crystals, anchors, pearls, golden apples and more, hotbar, inventory and offhand together. A count changes "
     "color when it runs low.",
     "Zählt deine Crystals, Anker, Perlen, goldenen Äpfel und mehr, Hotbar, Inventar und Offhand zusammen. Wird etwas knapp, "
     "wechselt die Zahl die Farbe."},
    {"Icon size", "Icon-Größe"},
    {"Warning color", "Warnfarbe"},
    {"Orange", "Orange"},
    {"The arrows change the order.", "Mit den Pfeilen änderst du die Reihenfolge."},
    {"The arrows change the order. Click an item to set where its warning starts.",
     "Mit den Pfeilen änderst du die Reihenfolge. Klick ein Item an und stell ein, ab wann es warnt."},
    {"The count changes color at this number and below. 0 only warns when it's gone.",
     "Ab diesem Wert wechselt die Zahl die Farbe. 0 warnt erst, wenn nichts mehr da ist."},
};
static const i18n::Table table(german);
