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
#include <cfloat>
#include <cmath>
#include <string>

InventoryHud::InventoryHud()
    : Module("Inventory HUD",
             "Shows your 9×3 main inventory on screen with real Minecraft item icons and stack counts, so you can "
             "check spare totems, pearls, XP bottles and blocks without opening your inventory.") {
    present("Inventory HUD", "HUD", "inventory", "Live 9×3 inventory grid with real icons and counts.");
    hud::add({this, &place_, [this](float k) { return measure(k); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, alpha, true); }});
    world::onTick([this](uintptr_t player) { tick(player); }, "Inventory HUD tick");
}

bool InventoryHud::available() const { return world::hooked() && !inv::broken(); }

void InventoryHud::readSettings() {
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

    std::array<SlotData, 27> next{};
    for (int i = 0; i < 27; i++) {
        if (curPtr[size_t(i)] && curCnt[size_t(i)] > 0) {
            std::string id = equip::itemId(curPtr[size_t(i)]);
            if (id != "minecraft:air") next[size_t(i)] = {std::move(id), curCnt[size_t(i)]};
        }
    }
    lastItemPtr_ = curPtr;
    lastCount_ = curCnt;
    static std::atomic<bool> told{false};
    logger::once(told, "inventory hud: slots read");
    std::scoped_lock g(dataLock_);
    grid_ = std::move(next);
}

bool InventoryHud::draws() const {
    return place_.visible() && GetTickCount64() - seenAt_.load(std::memory_order_relaxed) < 1500;
}

ImVec2 InventoryHud::measure(float k) const {
    float cell = std::round(24.f * k), gap = std::round(3.f * k), pad = std::round(6.f * k);
    return {std::round(pad * 2.f + cell * 9.f + gap * 8.f), std::round(pad * 2.f + cell * 3.f + gap * 2.f)};
}

ImVec2 InventoryHud::spot(ImVec2 size) const {
    float sc = ui::scale();
    ImVec2 view = ImGui::GetIO().DisplaySize;
    return {std::floor(view.x - size.x - 12.f * sc), std::max(12.f * sc, std::floor(view.y - size.y - 160.f * sc))};
}

void InventoryHud::paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample) const {
    std::array<SlotData, 27> list{};
    if (sample) {
        list[0] = {"minecraft:totem_of_undying", 1};
        list[1] = {"minecraft:totem_of_undying", 1};
        list[2] = {"minecraft:end_crystal", 64};
        list[3] = {"minecraft:obsidian", 64};
        list[4] = {"minecraft:respawn_anchor", 16};
        list[5] = {"minecraft:glowstone", 64};
        list[9] = {"minecraft:golden_apple", 32};
        list[10] = {"minecraft:ender_pearl", 16};
        list[11] = {"minecraft:experience_bottle", 64};
    } else {
        std::scoped_lock g(dataLock_);
        list = grid_;
    }

    ImVec2 size = measure(k);
    float cell = std::round(24.f * k), gap = std::round(3.f * k), pad = std::round(6.f * k);
    float icon = std::round(20.f * k), inset = std::floor((cell - icon) * 0.5f);
    float cntSz = 10.f * k * place_.numberMul();

    d->AddRectFilled(at, {at.x + size.x, at.y + size.y}, theme::panel(0.72f * alpha));
    d->AddRect(at, {at.x + size.x, at.y + size.y}, theme::line(0.85f * alpha));
    d->AddRectFilled(at, {at.x + size.x, at.y + std::max(2.f, std::round(2.f * k))}, theme::accent(0.9f * alpha));

    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 9; c++) {
            const auto& slot = list[size_t(r * 9 + c)];
            ImVec2 sa{at.x + pad + float(c) * (cell + gap), at.y + pad + float(r) * (cell + gap)};
            ImVec2 sb{sa.x + cell, sa.y + cell};
            d->AddRectFilled(sa, sb, IM_COL32(0, 0, 0, int(75 * alpha)));
            d->AddRect(sa, sb, theme::line(0.45f * alpha));
            if (slot.id.empty() || slot.count <= 0) continue;
            icons::drawById(d, slot.id, {sa.x + inset, sa.y + inset}, icon, alpha);
            if (slot.count > 1) {
                std::string txt = std::to_string(slot.count);
                ImVec2 ts = theme::mono()->CalcTextSizeA(cntSz, FLT_MAX, 0.f, txt.c_str());
                ImVec2 tp{std::round(sb.x - ts.x - 1.f), std::round(sb.y - ts.y)};
                d->AddText(theme::mono(), cntSz, {tp.x + 1.f, tp.y + 1.f}, IM_COL32(0, 0, 0, int(210 * alpha)), txt.c_str());
                d->AddText(theme::mono(), cntSz, tp, theme::text(alpha), txt.c_str());
            }
        }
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

void InventoryHud::drawSettings() {
    hud::settings(place_);
}

static const i18n::Entry german[] = {
    {"Live 9×3 inventory grid with real icons and counts.", "Live-9×3-Inventar mit echten Icons und Mengen."},
    {"Shows your 9×3 main inventory on screen with real Minecraft item icons and stack counts, so you can "
     "check spare totems, pearls, XP bottles and blocks without opening your inventory.",
     "Zeigt dein 9×3-Inventar direkt auf dem Bildschirm mit echten Minecraft-Icons und Stückzahlen, "
     "damit du Reserve-Totems, Perlen, XP-Flaschen und Blöcke im Blick hast, ohne das Inventar zu öffnen."},
    {"Hide while a game screen is open", "Ausblenden, wenn ein Spielmenü offen ist"},
};
static const i18n::Table table(german);
