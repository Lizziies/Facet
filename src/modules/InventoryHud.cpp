#include "InventoryHud.hpp"
#include "ItemIcons.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Equipment.hpp"
#include "game/Inventory.hpp"
#include "game/World.hpp"
#include "hook/Input.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <string>

namespace {

constexpr const char* colors[] = {"White", "Accent", "Custom"};

}

InventoryHud::InventoryHud()
    : Module("Inventory HUD",
             "The three rows of your inventory on screen, so you see your spare totems, pearls and XP bottles without opening "
             "it.") {
    present("Inventory HUD", "HUD", "inventory", "Your inventory live on the screen.");
    hud::add({this, &place_, [this](float k) { return measure(k); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, alpha, true); }});
    world::onTick([this](uintptr_t player) { tick(player); }, "Inventory HUD tick");
}

bool InventoryHud::available() const { return world::hooked() && !inv::broken(); }

void InventoryHud::onEnable() { icons::needIcons(icons::InventoryUse, true); }

void InventoryHud::onDisable() { icons::needIcons(icons::InventoryUse, false); }

void InventoryHud::readSettings() {
    slots_ = setting("slots", true);
    counts_ = setting("counts", true);
    hideEmpty_ = setting("hideEmpty", false);
    gap_ = std::clamp(setting("gap", 3), 0, 12);
    color_ = std::clamp(setting("color", 0), 0, int(std::size(colors)) - 1);
    own_.load(settings(), "colorCustom");
    place_.load(settings());
}

void InventoryHud::tick(uintptr_t player) {
    if (!enabled() || !player) return;
    game::Ref me = equip::refOf(player);
    equip::ready(me);
    inv::Slots s;
    if (!inv::slots(player, inv::ready() ? 0 : world::carriedItem(player), s)) return;

    bool dirty = false;
    std::array<uintptr_t, 27> curPtr{};
    std::array<int, 27> curCnt{};
    for (int i = 0; i < 27; i++) {
        uintptr_t stack = s.first + uintptr_t(i + 9) * uintptr_t(s.stride);
        uintptr_t it = inv::item(stack);
        int c = it ? std::max(0, inv::count(stack)) : 0;
        curPtr[size_t(i)] = it;
        curCnt[size_t(i)] = c;
        if (it != lastItemPtr_[size_t(i)] || c != lastCount_[size_t(i)]) dirty = true;
    }
    seenAt_.store(GetTickCount64(), std::memory_order_relaxed);
    if (!dirty) return;

    auto next = std::make_shared<Grid>();
    for (int i = 0; i < 27; i++) {
        if (curPtr[size_t(i)] && curCnt[size_t(i)] > 0) {
            std::string id = equip::itemId(curPtr[size_t(i)]);
            if (id != "minecraft:air") (*next)[size_t(i)] = {std::move(id), curCnt[size_t(i)]};
        }
    }
    holds_.store(std::ranges::any_of(*next, [](const SlotData& s) { return !s.id.empty(); }), std::memory_order_relaxed);
    lastItemPtr_ = curPtr;
    lastCount_ = curCnt;
    static std::atomic<bool> told{false};
    logger::once(told, "inventory hud: slots read");
    std::scoped_lock g(dataLock_);
    grid_ = std::move(next);
}

bool InventoryHud::draws() const {
    if (hideEmpty_ && !holds_.load(std::memory_order_relaxed)) return false;
    return place_.visible() && GetTickCount64() - seenAt_.load(std::memory_order_relaxed) < 1500;
}

InventoryHud::Sizes InventoryHud::sizes(float k) const {
    const look::Look& l = place_.face();
    return {std::round(24.f * k), std::round(20.f * k), std::round(float(gap_) * k), l.boxAlpha > 0 ? std::round(8.f * k * float(l.room) / 100.f) : 0.f};
}

ImVec2 InventoryHud::measure(float k) const {
    const Sizes z = sizes(k);
    return {z.pad * 2.f + z.cell * 9.f + z.gap * 8.f, z.pad * 2.f + z.cell * 3.f + z.gap * 2.f};
}

ImVec2 InventoryHud::spot(ImVec2 size) const {
    float sc = ui::scale();
    ImVec2 view = ImGui::GetIO().DisplaySize;
    return {std::floor(view.x - size.x - look::margin()), std::max(look::margin(), std::floor(view.y - size.y - 176.f * sc))};
}

void InventoryHud::paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample) const {
    static const Grid sampleGrid = [] {
        Grid g{};
        g[0] = {"minecraft:totem_of_undying", 1};
        g[1] = {"minecraft:totem_of_undying", 1};
        g[2] = {"minecraft:end_crystal", 64};
        g[3] = {"minecraft:obsidian", 64};
        g[4] = {"minecraft:respawn_anchor", 16};
        g[5] = {"minecraft:glowstone", 64};
        g[9] = {"minecraft:golden_apple", 32};
        g[10] = {"minecraft:ender_pearl", 16};
        g[11] = {"minecraft:experience_bottle", 64};
        return g;
    }();
    static const Grid emptyGrid{};
    std::shared_ptr<const Grid> snap;
    if (!sample) {
        std::scoped_lock g(dataLock_);
        snap = grid_;
    }
    const Grid& list = sample ? sampleGrid : snap ? *snap : emptyGrid;

    const look::Look& l = place_.face();
    const Sizes z = sizes(k);
    const ImVec2 size = measure(k);
    look::Box box{at, at + size};
    box.round = 1.2f;
    box.right = at.x + size.x * 0.5f > hud::middle().x;
    if (l.boxAlpha > 0) look::box(d, l, box, k, alpha);
    const float inset = std::floor((z.cell - z.icon) * 0.5f);
    const look::Type type = look::figures(l, 12.f * k * l.grown * place_.numberMul());
    const ImU32 ink = color_ == 1 ? theme::accent2(1.f) : color_ == 2 ? theme::rgba(own_.rgb(), 1.f) : theme::text(1.f);
    look::Look count = l;
    if (count.textShadow == look::NoShadow) count.textShadow = look::HardShadow;
    auto cornerOf = [&](size_t i) { return at + ImVec2{z.pad + float(i % 9) * (z.cell + z.gap), z.pad + float(i / 9) * (z.cell + z.gap)}; };
    if (slots_)
        for (size_t i = 0; i < list.size(); i++) look::slot(d, l, cornerOf(i), cornerOf(i) + ImVec2{z.cell, z.cell}, k, alpha);
    for (size_t i = 0; i < list.size(); i++) {
        const SlotData& slot = list[i];
        if (slot.id.empty() || slot.count <= 0) continue;
        const ImVec2 a = cornerOf(i);
        icons::drawById(d, slot.id, a + ImVec2{inset, inset}, z.icon, alpha);
        if (slot.count < 2 || !counts_) continue;
        char buf[16];
        auto [end, ec] = std::to_chars(buf, buf + sizeof(buf), slot.count);
        const std::string_view text(buf, ec == std::errc{} ? size_t(end - buf) : 0);
        look::put(d, count, type, {a.x + z.cell - look::width(type, text), a.y + z.cell - (type.base - type.top) * 0.5f - std::round(k)}, ink, text, k, alpha);
    }
}

void InventoryHud::onFrame(ImDrawList* draw) {
    if (!draws()) return;
    float k = place_.scale();
    ImVec2 size = measure(k);
    int from = draw->VtxBuffer.Size;
    paint(draw, place_.at(size, spot(size)), k, 1.f, false);
    hud::dim(draw, from, place_.opacity);
}

void InventoryHud::drawText() {
    number("Gap between the slots", gap_, "gap", 0, 12, "%d px", nullptr, &place_);
    theme::heading("Numbers");
    flag("Stack counts", counts_, "counts");
    if (counts_) ink("Number color", "color", colors, color_, own_);
}

void InventoryHud::drawSettings() {
    theme::heading("Slots");
    flag("Show the slots", slots_, "slots");
    flag("Hide while it is empty", hideEmpty_, "hideEmpty");
}

static const i18n::Entry german[] = {
    {"Slots", "Felder"},
    {"Show the slots", "Felder zeigen"},
    {"Gap between the slots", "Abstand zwischen den Feldern"},
    {"Your inventory live on the screen.", "Dein Inventar live im Bild."},
    {"The three rows of your inventory on screen, so you see your spare totems, pearls and XP bottles without opening it.",
     "Die drei Reihen deines Inventars im Bild. So siehst du deine Reserve an Totems, Perlen und XP-Flaschen, ohne es zu "
     "öffnen."},
    {"Hide while it is empty", "Ausblenden, solange es leer ist"},
    {"Numbers", "Zahlen"},
    {"Stack counts", "Stückzahlen"},
};
static const i18n::Table table(german);
