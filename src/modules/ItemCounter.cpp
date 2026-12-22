#include "ItemCounter.hpp"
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

constexpr const char* styleNames[] = {"Pill", "Tiles", "Clean"};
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
    float icon, text, name, small, padX, padY, gap, iconGap, nameGap, tile, tileIcon;
};

Metrics metrics(float k, int style, int layout, int spacing, float numMul, float textMul) {
    Metrics m{};
    m.icon = std::round(18.f * k);
    m.text = std::round(15.f * k * numMul);
    m.name = std::round(12.5f * k * textMul);
    m.small = std::round(12.f * k * numMul);
    m.padX = style == ItemCounter::Pill ? std::round(11.f * k) : 0.f;
    m.padY = style == ItemCounter::Pill ? std::round((layout == ItemCounter::Row ? 6.f : 9.f) * k) : 0.f;
    float gap = float(spacing) * k;
    m.gap = std::round(style == ItemCounter::Tiles ? gap * 0.5f : layout == ItemCounter::Row ? gap : gap * 0.55f);
    m.iconGap = std::round(5.f * k);
    m.nameGap = std::round(8.f * k);
    m.tile = std::round(32.f * k);
    m.tileIcon = std::round(20.f * k);
    return m;
}

struct Extent {
    float w, h, num, name;
};

// Digits keep the width of the count's length, so a count that ticks down does not shake the row.
float numberWidth(const Metrics& m, int count, int least = 2) {
    static const char zeros[] = "00000";
    int n = std::clamp(digits(count), least, 5);
    return std::ceil(textSize(theme::bold(), m.text, zeros + (5 - n)).x);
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
             "Shows how many End Crystals, anchors, glowstone, obsidian, pearls, golden apples and XP bottles you still "
             "carry, hotbar, inventory and offhand together. Pick the items, the look and when it shows; a count turns "
             "red when it runs low. Facet only reads your own inventory once per tick and sends nothing.") {
    present("Item Counter", "Crystal", "counter", "How many crystals, anchors and pearls you have left.");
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
    animate_ = config::read(s, "animate", true);
    deltas_ = config::read(s, "deltas", false);
    place_.load(s);
}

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
    s["animate"] = animate_;
    s["deltas"] = deltas_;
    place_.store(s);
    saved();
}

// the slots only need the tick hook; the layout itself is searched for in game and checked
bool ItemCounter::available() const { return world::hooked() && !inv::broken(); }

void ItemCounter::onDisable() {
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
    return {std::floor(18.f * ui::scale()), std::floor((io.DisplaySize.y - size.y) * 0.5f)};
}

ImVec2 ItemCounter::measure(const Cell* cells, int n, float k) const {
    Metrics m = metrics(k, style_, layout_, spacing_, place_.numberMul(), place_.textMul());
    float textH = std::round(textSize(theme::bold(), m.text, "0").y);
    float num = 0.f, name = 0.f;
    for (int i = 0; i < n; i++) {
        num = std::max(num, numberWidth(m, cells[i].count));
        if (names_) name = std::max(name, std::ceil(textSize(theme::regular(), m.name, i18n::tr(items[cells[i].item].label)).x));
    }
    float along = 0.f, across = 0.f, weight = 0.f;
    for (int i = 0; i < n; i++) {
        const Cell& c = cells[i];
        float s = ease(c.shown);
        float w, h;
        if (style_ == Tiles) {
            w = m.tile + (names_ && layout_ == Column ? m.nameGap + name : 0.f);
            h = m.tile;
        } else {
            float myNum = layout_ == Column ? num : numberWidth(m, c.count, 1);
            float myName = !names_ ? 0.f : layout_ == Column ? name : std::ceil(textSize(theme::regular(), m.name, i18n::tr(items[c.item].label)).x);
            w = m.icon + m.iconGap + myNum + (names_ ? m.nameGap + myName : 0.f);
            h = std::max(m.icon, textH);
        }
        along += (layout_ == Row ? w : h) * s;
        across = std::max(across, layout_ == Row ? h : w);
        weight += s;
    }
    along += m.gap * std::max(0.f, weight - 1.f);
    if (n == 0) across = std::round(m.icon);
    ImVec2 size = layout_ == Row ? ImVec2{along, across} : ImVec2{across, along};
    return {std::round(size.x + m.padX * 2.f), std::round(size.y + m.padY * 2.f)};
}

void ItemCounter::paint(ImDrawList* d, ImVec2 at, float k, float alpha, const Cell* cells, int n) const {
    Metrics m = metrics(k, style_, layout_, spacing_, place_.numberMul(), place_.textMul());
    ImVec2 size = measure(cells, n, k);
    float a = ease(alpha);
    float t = float(ImGui::GetTime());
    float textH = std::round(textSize(theme::bold(), m.text, "0").y);
    float num = 0.f;
    for (int i = 0; i < n; i++) num = std::max(num, numberWidth(m, cells[i].count));
    if (style_ == Pill) {
        float r = layout_ == Row ? std::floor(size.y * 0.5f) : std::min(std::round(12.f * k), std::floor(size.y * 0.5f));
        d->AddRectFilled(at, {at.x + size.x, at.y + size.y}, theme::panel(0.86f * a), r);
        d->AddRect(at, {at.x + size.x, at.y + size.y}, theme::muted(0.22f * a), r, 0, 1.f);
    }

    struct Placed {
        ImVec2 box;
        float w, h, alpha;
        bool low;
    } placed[ItemCount];
    float cursor = layout_ == Row ? at.x + m.padX : at.y + m.padY;
    float rowH = std::max(m.icon, textH);
    for (int i = 0; i < n; i++) {
        const Cell& c = cells[i];
        float s = ease(c.shown);
        float h = style_ == Tiles ? m.tile : rowH;
        float w = style_ == Tiles ? m.tile : m.icon + m.iconGap + (layout_ == Column ? num : numberWidth(m, c.count, 1));
        ImVec2 box = layout_ == Row ? ImVec2{std::round(cursor), std::round(at.y + (size.y - h) * 0.5f)} : ImVec2{std::round(at.x + m.padX), std::round(cursor)};
        placed[i] = {box, w, h, a * s, low(c.item, c.count)};
        float extent = layout_ == Row ? w : h;
        if (layout_ == Row && names_ && style_ != Tiles)
            extent += m.nameGap + std::ceil(textSize(theme::regular(), m.name, i18n::tr(items[c.item].label)).x);
        cursor += (extent + m.gap) * s;
    }

    // tiles and stand-in icons first, then every icon with the sampler that keeps pixels sharp, then the text
    for (int i = 0; i < n; i++) {
        const Placed& p = placed[i];
        if (p.alpha <= 0.f) continue;
        if (style_ == Tiles) {
            ImVec2 b{p.box.x + m.tile, p.box.y + m.tile};
            float r = std::round(7.f * k);
            d->AddRectFilled(p.box, b, theme::panel(0.84f * p.alpha), r);
            ImU32 edge = p.low ? theme::bad(0.75f * p.alpha) : theme::muted(0.22f * p.alpha);
            d->AddRect(p.box, b, edge, r, 0, p.low ? 1.5f * k : 1.f);
        }
        if (!textured(cells[i].item)) {
            float side = style_ == Tiles ? m.tileIcon : m.icon;
            ImVec2 o = style_ == Tiles ? ImVec2{p.box.x + std::round((m.tile - side) * 0.5f), p.box.y + std::round((m.tile - side) * 0.5f) - std::round(2.f * k)}
                                       : ImVec2{p.box.x, p.box.y + std::round((p.h - side) * 0.5f)};
            drawIcon(d, cells[i].item, o, side, (cells[i].count > 0 ? 1.f : 0.45f) * p.alpha);
        }
    }
    auto& pio = ImGui::GetPlatformIO();
    if (pio.DrawCallback_SetSamplerNearest) d->AddCallback(pio.DrawCallback_SetSamplerNearest, nullptr);
    for (int i = 0; i < n; i++) {
        const Placed& p = placed[i];
        if (p.alpha <= 0.f || !textured(cells[i].item)) continue;
        float side = style_ == Tiles ? m.tileIcon : m.icon;
        ImVec2 o = style_ == Tiles ? ImVec2{p.box.x + std::round((m.tile - side) * 0.5f), p.box.y + std::round((m.tile - side) * 0.5f) - std::round(2.f * k)}
                                   : ImVec2{p.box.x, p.box.y + std::round((p.h - side) * 0.5f)};
        drawIcon(d, cells[i].item, o, side, (cells[i].count > 0 ? 1.f : 0.45f) * p.alpha);
    }
    if (pio.DrawCallback_SetSamplerLinear) d->AddCallback(pio.DrawCallback_SetSamplerLinear, nullptr);

    for (int i = 0; i < n; i++) {
        const Cell& c = cells[i];
        const Placed& p = placed[i];
        if (p.alpha <= 0.f) continue;
        ImU32 ink = c.count == 0 ? theme::muted(p.alpha) : theme::rgba(numberRgb(), p.alpha);
        if (p.low) {
            float beat = pulse_ ? 0.5f + 0.5f * std::sin(t * 5.5f) : 1.f;
            ink = blend(theme::rgba(numberRgb(), p.alpha), theme::bad(p.alpha), 0.55f + 0.45f * beat);
        }
        if (c.flash > 0.f) ink = blend(ink, theme::accent(p.alpha), c.flash);
        else if (c.flash < 0.f) ink = blend(ink, theme::bad(p.alpha), -c.flash * 0.8f);
        std::string label = std::to_string(c.count);
        float grow = 1.f + 0.24f * ease(c.bump);
        ImVec2 numAt;
        float size1;
        if (style_ == Tiles) {
            size1 = m.small;
            ImVec2 ts = textSize(theme::bold(), size1, label.c_str());
            numAt = {p.box.x + m.tile - ts.x - std::round(4.f * k), p.box.y + m.tile - ts.y - std::round(1.f * k)};
        } else {
            size1 = m.text;
            numAt = {p.box.x + m.icon + m.iconGap, std::round(p.box.y + (p.h - textH) * 0.5f)};
        }
        ImVec2 base = textSize(theme::bold(), size1, label.c_str());
        float sizeNow = size1 * grow;
        ImVec2 big = textSize(theme::bold(), sizeNow, label.c_str());
        // grows around its own middle in rows and tiles, from its left edge in a column, so the column stays aligned
        float dx = layout_ == Column && style_ != Tiles ? 0.f : (big.x - base.x) * 0.5f;
        ImVec2 pos{std::round(numAt.x - dx), std::round(numAt.y - (big.y - base.y) * 0.5f)};
        if (style_ != Pill) d->AddText(theme::bold(), sizeNow, {pos.x + std::max(1.f, std::round(k)), pos.y + std::max(1.f, std::round(k))}, IM_COL32(0, 0, 0, int(150.f * p.alpha)), label.c_str());
        d->AddText(theme::bold(), sizeNow, pos, ink, label.c_str());

        if (names_ && (style_ != Tiles || layout_ == Column)) {
            const char* name = i18n::tr(items[c.item].label);
            float x = style_ == Tiles ? p.box.x + m.tile + m.nameGap
                                      : p.box.x + m.icon + m.iconGap + (layout_ == Column ? num : numberWidth(m, c.count, 1)) + m.nameGap;
            ImVec2 ns = textSize(theme::regular(), m.name, name);
            ImVec2 np{std::round(x), std::round(p.box.y + (p.h - ns.y) * 0.5f)};
            if (style_ == Clean) d->AddText(theme::regular(), m.name, {np.x + 1.f, np.y + 1.f}, IM_COL32(0, 0, 0, int(130.f * p.alpha)), name);
            d->AddText(theme::regular(), m.name, np, theme::muted(p.alpha), name);
        }

        if (c.delta != 0 && c.deltaAge < 1.f) {
            std::string change = c.delta > 0 ? "+" + std::to_string(c.delta) : "-" + std::to_string(-c.delta);
            float fade = (1.f - c.deltaAge) * (1.f - c.deltaAge) * p.alpha;
            ImVec2 cs = textSize(theme::bold(), m.small, change.c_str());
            float rise = std::round(14.f * k * ease(c.deltaAge));
            ImVec2 cp{std::round(numAt.x + base.x * 0.5f - cs.x * 0.5f), std::round(numAt.y - cs.y * 0.7f - rise)};
            ImU32 col = c.delta > 0 ? theme::accent(fade) : theme::bad(fade);
            d->AddText(theme::bold(), m.small, {cp.x + 1.f, cp.y + 1.f}, IM_COL32(0, 0, 0, int(140.f * fade)), change.c_str());
            d->AddText(theme::bold(), m.small, cp, col, change.c_str());
        }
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
    float sc = ui::scale();
    float width = ImGui::GetContentRegionAvail().x;
    Cell cells[ItemCount];
    int n = fresh() ? sample(cells, FromGame) : 0;
    if (n == 0) n = sample(cells, Demo);
    float k = place_.scale();
    ImVec2 box = measure(cells, n, k);
    float room = width - 24.f * sc;
    if (box.x > room && box.x > 0.f) {
        k *= room / box.x;
        box = measure(cells, n, k);
    }
    float h = std::max(box.y + 28.f * sc, 92.f * sc);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* d = ImGui::GetWindowDrawList();
    float r = theme::corner();
    d->AddRectFilled(p, {p.x + width, p.y + h}, theme::raised(1.f), r);
    d->AddRect(p, {p.x + width, p.y + h}, theme::line(1.f), r, 0, 1.f);
    if (n > 0) {
        int from = d->VtxBuffer.Size;
        paint(d, {std::floor(p.x + (width - box.x) * 0.5f), std::floor(p.y + (h - box.y) * 0.5f)}, k, 1.f, cells, n);
        hud::dim(d, from, place_.opacity);
    } else {
        const char* none = i18n::tr("Turn on at least one item below.");
        ImVec2 t = textSize(theme::regular(), 13.f * sc, none);
        d->AddText(theme::regular(), 13.f * sc, {std::round(p.x + (width - t.x) * 0.5f), std::round(p.y + (h - t.y) * 0.5f)}, theme::muted(1.f), none);
    }
    ImGui::Dummy({width, h});
    bool packIcons = true;
    for (int i = 0; i < ItemCount; i++) packIcons &= !on_[size_t(i)] || icons::fromPack(items[i].icon);
    if (!packIcons) theme::hint("Icons come from your texture pack once the item has been in a slot on screen; until then the game's own.");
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
        theme::hint("The count turns red at this number and below. 0 only warns when it's gone.");
        ImGui::Dummy({0.f, 4.f * sc});
    }
    ImGui::PopID();
}

void ItemCounter::drawSettings() {
    float sc = ui::scale();
    preview();
    ImGui::Dummy({0.f, 4.f * sc});
    auto pick = [&](const char* id, std::span<const char* const> names, int& value) {
        int v = value;
        if (!theme::chips(id, names, v)) return;
        value = v;
        save();
    };
    auto flag = [&](const char* label, bool& value, bool usable = true) {
        if (!theme::toggleRow(label, value, usable)) return;
        value = !value;
        save();
    };

    theme::heading("Look");
    pick("style", styleNames, style_);
    ImGui::Dummy({0.f, 4.f * sc});
    pick("layout", layoutNames, layout_);
    ImGui::Dummy({0.f, 6.f * sc});
    hud::settings(place_);
    if (hud::slider(place_, "Spacing", &spacing_, 0, 30, "%d px")) save();
    flag("Item names", names_);
    flag("Hide items you don't have", hideEmpty_);
    ImVec2 row = ImGui::GetCursorScreenPos();
    theme::rowLabel("Number color", 18.f * sc);
    ImGui::SetCursorScreenPos({row.x, row.y + 26.f * sc});
    if (theme::ownSwatches("color", swatches, color_, own_)) save();
    ImGui::Dummy({0.f, 2.f * sc});

    theme::heading("When it shows");
    pick("show", showNames, show_);
    ImGui::Dummy({0.f, 6.f * sc});
    static const char* const showHints[] = {
        "Always while you're in a world.",
        "Only while one of the counted items is in your hand.",
        "From your first hit or used item until a moment after the fight.",
        "Only while one of the items is at its warning or below.",
    };
    theme::hint(showHints[show_]);
    ImGui::Dummy({0.f, 4.f * sc});
    if (show_ == Fights && theme::slider("Stays after a fight", &stay_, 5, 60, i18n::tr("%d s"))) save();

    theme::heading("Running low");
    flag("Warn when running low", warnLow_);
    flag("Pulse", pulse_, warnLow_);
    if (warnLow_) theme::hint("Click an item below to set where its warning starts.");

    theme::heading("Changes");
    flag("Animate changes", animate_);
    flag("Show + and - on change", deltas_);

    theme::heading("Items");
    for (int pos = 0; pos < ItemCount; pos++) itemRow(pos);
    theme::hint("The arrows change the order. Totems are left out on purpose: OderSo's Totem Count shows them.");
    ImGui::Dummy({0.f, 6.f * sc});
    const char* state = inv::broken() ? "not found on this version" : !enabled() ? "starts when the module is on" : searching_ ? "looking for it" : fresh() ? "read every tick" : "waiting for a world";
    theme::stat("Your inventory", i18n::tr(state));
    ImGui::Dummy({0.f, 12.f * sc});
}

static const i18n::Entry german[] = {
    {"How many crystals, anchors and pearls you have left.", "Wie viele Crystals, Anker und Perlen du noch hast."},
    {"Shows how many End Crystals, anchors, glowstone, obsidian, pearls, golden apples and XP bottles you still "
     "carry, hotbar, inventory and offhand together. Pick the items, the look and when it shows; a count turns "
     "red when it runs low. Facet only reads your own inventory once per tick and sends nothing.",
     "Zeigt, wie viele End-Crystals, Anker, Glowstone, Obsidian, Perlen, goldene Äpfel und XP-Flaschen du noch dabei hast: "
     "Hotbar, Inventar und Offhand zusammen. Du wählst die Items, den Look und wann es erscheint; eine Zahl wird rot, wenn "
     "es knapp wird. Facet liest nur einmal pro Tick dein eigenes Inventar und sendet nichts."},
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
    {"Pill", "Pille"},
    {"Tiles", "Kacheln"},
    {"Clean", "Schlicht"},
    {"Row", "Zeile"},
    {"Column", "Spalte"},
    {"Always", "Immer"},
    {"Holding one", "In der Hand"},
    {"In fights", "Im Kampf"},
    {"Running low", "Wenn knapp"},
    {"Look", "Aussehen"},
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
    {"Always while you're in a world.", "Immer, solange du in einer Welt bist."},
    {"Only while one of the counted items is in your hand.", "Nur, solange eins der gezählten Items in deiner Hand ist."},
    {"From your first hit or used item until a moment after the fight.",
     "Ab deinem ersten Schlag oder verbrauchten Item bis kurz nach dem Kampf."},
    {"Only while one of the items is at its warning or below.", "Nur, solange eins der Items bei seiner Warnung oder darunter ist."},
    {"Stays after a fight", "Bleibt nach dem Kampf"},
    {"%d s", "%d s"},
    {"Hide in game screens", "In Spiel-Menüs ausblenden"},
    {"Inventory, chests and the pause screen. Off, it shows there too, which helps while you refill.",
     "Inventar, Kisten und Pausenmenü. Aus heißt, es bleibt dort sichtbar, das hilft beim Nachfüllen."},
    {"Warn when running low", "Warnen, wenn es knapp wird"},
    {"Pulse", "Pulsieren"},
    {"Click an item below to set where its warning starts.", "Klick unten auf ein Item, um einzustellen, ab wann es warnt."},
    {"Changes", "Änderungen"},
    {"Animate changes", "Änderungen animieren"},
    {"Show + and - on change", "+ und - bei Änderung zeigen"},
    {"Items", "Items"},
    {"warn at {}", "Warnung bei {}"},
    {"Warn at", "Warnen bei"},
    {"The count turns red at this number and below. 0 only warns when it's gone.",
     "Die Zahl wird bei diesem Wert und darunter rot. 0 warnt erst, wenn nichts mehr da ist."},
    {"The arrows change the order. Totems are left out on purpose: OderSo's Totem Count shows them.",
     "Mit den Pfeilen änderst du die Reihenfolge. Totems fehlen mit Absicht, die zeigt OderSos Totem Count."},
    {"Your inventory", "Dein Inventar"},
    {"not found on this version", "auf dieser Version nicht gefunden"},
    {"starts when the module is on", "startet, sobald das Modul an ist"},
    {"looking for it", "wird gesucht"},
    {"read every tick", "wird jeden Tick gelesen"},
    {"waiting for a world", "wartet auf eine Welt"},
    {"Turn on at least one item below.", "Schalte unten mindestens ein Item an."},
    {"Icons come from your texture pack once the item has been in a slot on screen; until then the game's own.",
     "Die Icons kommen aus deinem Texturenpaket, sobald das Item einmal in einem Slot zu sehen war, bis dahin die des Spiels."},
};
static const i18n::Table table(german);
