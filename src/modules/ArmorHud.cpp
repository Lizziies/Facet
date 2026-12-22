#include "ArmorHud.hpp"
#include "ItemIcons.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Equipment.hpp"
#include "game/Memory.hpp"
#include "game/World.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <string>

namespace {
constexpr const char* ahLayouts[] = {"Vertical", "Horizontal"};
constexpr const char* ahModes[] = {"Icon & bar", "Percent", "Points"};

ImU32 durColor(float pct, float alpha) {
    if (pct > 0.5f) return theme::good(alpha);
    if (pct > 0.22f) return theme::amber(alpha);
    return theme::bad(alpha);
}
}

ArmorHud::ArmorHud()
    : Module("ArmorHUD",
             "Shows your worn helmet, chestplate, leggings and boots with Minecraft's real item textures, "
             "colour-coded durability bars and remaining durability numbers.") {
    present("ArmorHUD", "HUD", "armor", "Worn armor with real icons and live durability.");
    hud::add({this, &place_, [this](float k) { return measure(k); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, alpha, true); }});
    world::onTick([this](uintptr_t player) { tick(player); }, "ArmorHUD tick");
}

bool ArmorHud::available() const { return world::hooked(); }

void ArmorHud::readSettings() {
    layout_ = std::clamp(setting("layout", 0), 0, int(std::size(ahLayouts)) - 1);
    mode_ = std::clamp(setting("mode", 1), 0, int(std::size(ahModes)) - 1);
    showBar_ = setting("showBar", true);
    place_.load(settings());
}

void ArmorHud::tick(uintptr_t player) {
    if (!enabled() || !player) return;
    game::Ref me = equip::refOf(player);
    if (!equip::ready(me)) return;
    int itemAt = sigs::offset("stack.item", 8);
    std::array<Piece, 4> next{};
    for (int i = 0; i < 4; i++) {
        uintptr_t st = equip::armorStack(me, i);
        if (!st) continue;
        uintptr_t it = mem::pointer(mem::pointer(st + uintptr_t(itemAt)));
        if (!it) continue;
        std::string id = equip::itemId(it);
        if (id.empty() || id == "minecraft:air") continue;
        auto dur = equip::durability(st);
        next[size_t(i)] = {std::move(id), dur.current, dur.max, dur.valid};
    }
    static std::atomic<bool> told{false};
    if (auto worn = std::ranges::find_if(next, [](const Piece& p) { return !p.id.empty(); }); worn != next.end())
        logger::once(told, "armor hud: first piece read, {}", worn->valid ? "with durability" : "without durability");
    {
        std::scoped_lock g(dataLock_);
        pieces_ = std::move(next);
    }
    seenAt_.store(GetTickCount64(), std::memory_order_relaxed);
}

bool ArmorHud::draws() const {
    return place_.visible() && GetTickCount64() - seenAt_.load(std::memory_order_relaxed) < 1500;
}

float ArmorHud::textWidth(float k) const {
    int m = mode_.load();
    return m == 0 ? 0.f : std::round((m == 1 ? 36.f : 34.f) * k * place_.numberMul());
}

ImVec2 ArmorHud::measure(float k) const {
    float icon = std::round(24.f * k), pad = std::round(6.f * k), gap = std::round(5.f * k);
    float numMul = place_.numberMul();
    bool horiz = layout_.load() == 1;
    int m = mode_.load();
    float textW = textWidth(k);
    if (horiz) {
        float cellW = std::max(icon, textW) + std::round(4.f * k);
        float h = icon + (showBar_ ? std::round(5.f * k) : 0.f) + (m > 0 ? std::round(13.f * k * numMul) : 0.f);
        return {std::round(pad * 2.f + cellW * 4.f + gap * 3.f), std::round(pad * 2.f + h)};
    }
    float rowW = icon + (textW > 0.f ? std::round(6.f * k) + textW : 0.f);
    float rowH = icon + (showBar_ ? std::round(4.f * k) : 0.f);
    return {std::round(pad * 2.f + rowW), std::round(pad * 2.f + rowH * 4.f + gap * 3.f)};
}

ImVec2 ArmorHud::spot(ImVec2 size) const {
    float sc = ui::scale();
    ImVec2 view = ImGui::GetIO().DisplaySize;
    return {std::floor(view.x - size.x - 12.f * sc), std::floor(view.y - size.y - 12.f * sc)};
}

void ArmorHud::paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample) const {
    std::array<Piece, 4> list{};
    if (sample) {
        list = {
            Piece{"minecraft:netherite_helmet", 370, 407, true},
            Piece{"minecraft:netherite_chestplate", 495, 592, true},
            Piece{"minecraft:netherite_leggings", 240, 555, true},
            Piece{"minecraft:netherite_boots", 88, 481, true},
        };
    } else {
        std::scoped_lock g(dataLock_);
        list = pieces_;
    }
    bool any = false;
    for (const auto& p : list) any |= !p.id.empty();
    if (!any) return;

    ImVec2 size = measure(k);
    float icon = std::round(24.f * k), pad = std::round(6.f * k), gap = std::round(5.f * k);
    bool horiz = layout_.load() == 1;
    int m = mode_.load();
    float barH = std::max(2.f, std::round(2.5f * k));
    float txtSz = 11.5f * k * place_.numberMul();

    d->AddRectFilled(at, {at.x + size.x, at.y + size.y}, theme::panel(0.72f * alpha));
    d->AddRect(at, {at.x + size.x, at.y + size.y}, theme::line(0.85f * alpha));
    float edgeW = std::max(2.f, std::round(2.f * k));
    d->AddRectFilled({at.x + size.x - edgeW, at.y}, {at.x + size.x, at.y + size.y}, theme::accent(0.9f * alpha));

    for (int i = 0; i < 4; i++) {
        const auto& p = list[size_t(i)];
        float pct = p.valid && p.max > 0 ? std::clamp(float(p.cur) / float(p.max), 0.f, 1.f) : 1.f;
        std::string txt;
        if (p.valid && m == 1) txt = std::to_string(int(std::lround(pct * 100.f))) + "%";
        else if (p.valid && m == 2) txt = std::to_string(p.cur);

        if (horiz) {
            float cellW = std::max(icon, textWidth(k)) + std::round(4.f * k);
            float cx = at.x + pad + float(i) * (cellW + gap);
            ImVec2 ia{std::round(cx + (cellW - icon) * 0.5f), at.y + pad};
            if (!p.id.empty()) icons::drawById(d, p.id, ia, icon, alpha);
            float cy = ia.y + icon + std::round(2.f * k);
            if (showBar_ && p.valid) {
                d->AddRectFilled({ia.x, cy}, {ia.x + icon, cy + barH}, IM_COL32(0, 0, 0, int(170 * alpha)));
                d->AddRectFilled({ia.x, cy}, {ia.x + std::round(icon * pct), cy + barH}, durColor(pct, alpha));
                cy += barH + std::round(2.f * k);
            }
            if (!txt.empty()) {
                ImVec2 ts = theme::mono()->CalcTextSizeA(txtSz, FLT_MAX, 0.f, txt.c_str());
                d->AddText(theme::mono(), txtSz, {std::round(cx + (cellW - ts.x) * 0.5f), cy}, durColor(pct, alpha), txt.c_str());
            }
        } else {
            float rowH = icon + (showBar_ ? std::round(4.f * k) : 0.f);
            float ry = at.y + pad + float(i) * (rowH + gap);
            ImVec2 ia{at.x + pad, ry};
            if (!p.id.empty()) icons::drawById(d, p.id, ia, icon, alpha);
            if (showBar_ && p.valid) {
                float by = ia.y + icon + std::round(1.f * k);
                d->AddRectFilled({ia.x, by}, {ia.x + icon, by + barH}, IM_COL32(0, 0, 0, int(170 * alpha)));
                d->AddRectFilled({ia.x, by}, {ia.x + std::round(icon * pct), by + barH}, durColor(pct, alpha));
            }
            if (!txt.empty()) {
                ImVec2 ts = theme::mono()->CalcTextSizeA(txtSz, FLT_MAX, 0.f, txt.c_str());
                d->AddText(theme::mono(), txtSz, {std::round(ia.x + icon + 6.f * k), std::round(ia.y + (icon - ts.y) * 0.5f)},
                           durColor(pct, alpha), txt.c_str());
            }
        }
    }
}

void ArmorHud::onFrame(ImDrawList* draw) {
    if (!draws()) return;
    float k = place_.scale();
    ImVec2 size = measure(k);
    int from = draw->VtxBuffer.Size;
    paint(draw, place_.at(size, spot(size)), k, 1.f, false);
    hud::dim(draw, from, place_.opacity);
}

void ArmorHud::save() {
    auto& s = settings();
    s["layout"] = layout_.load();
    s["mode"] = mode_.load();
    s["showBar"] = showBar_.load();
    saved();
}

void ArmorHud::drawSettings() {
    hud::settings(place_);
    theme::heading("Look");
    int l = layout_, m = mode_;
    if (theme::chips("ahLayout", ahLayouts, l)) {
        layout_ = l;
        save();
    }
    if (theme::chips("ahMode", ahModes, m)) {
        mode_ = m;
        save();
    }
    bool sb = showBar_;
    if (theme::toggleRow("Show durability bar", sb)) {
        showBar_ = !sb;
        save();
    }
}

static const i18n::Entry german[] = {
    {"Worn armor with real icons and live durability.", "Getragene Rüstung mit echten Icons und Haltbarkeit."},
    {"Shows your worn helmet, chestplate, leggings and boots with Minecraft's real item textures, "
     "colour-coded durability bars and remaining durability numbers.",
     "Zeigt Helm, Brustplatte, Hose und Schuhe mit echten Minecraft-Texturen, farbigen Haltbarkeitsbalken und Restpunkten."},
    {"Vertical", "Vertikal"},
    {"Horizontal", "Horizontal"},
    {"Icon & bar", "Icon & Balken"},
    {"Percent", "Prozent"},
    {"Points", "Punkte"},
    {"Show durability bar", "Haltbarkeitsbalken zeigen"},
};
static const i18n::Table table(german);
