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
#include <charconv>
#include <cmath>
#include <string>

namespace {
constexpr const char* ahLayouts[] = {"Vertical", "Horizontal"};
constexpr const char* ahModes[] = {"No number", "Percent", "Points"};
constexpr const char* colors[] = {"By durability", "Normal", "Accent", "Custom"};

}

ArmorHud::ArmorHud()
    : Module("ArmorHUD",
             "Your armor with Minecraft's own icons and how worn it is, if you like with the tool in your hand and your "
             "offhand.") {
    present("ArmorHUD", "HUD", "armor", "Your armor with its durability.");
    hud::add({this, &place_, [this](float k) { return measure(k); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, alpha, pieces(true)); }});
    world::onTick([this](uintptr_t player) { tick(player); }, "ArmorHUD tick");
}

ImU32 ArmorHud::stateOf(float share) const {
    return share * 100.f <= float(red_) ? theme::bad(1.f) : share * 100.f <= float(amber_) ? theme::amber(1.f) : theme::good(1.f);
}

bool ArmorHud::available() const { return world::hooked(); }

void ArmorHud::onEnable() { icons::needIcons(icons::ArmorUse, true); }

void ArmorHud::onDisable() { icons::needIcons(icons::ArmorUse, false); }

void ArmorHud::readSettings() {
    layout_ = std::clamp(setting("layout", 0), 0, int(std::size(ahLayouts)) - 1);
    mode_ = std::clamp(setting("mode", 1), 0, int(std::size(ahModes)) - 1);
    showBar_ = setting("showBar", true);
    color_ = std::clamp(setting("color", 0), 0, int(std::size(colors)) - 1);
    own_.load(settings(), "colorCustom");
    gap_ = std::clamp(setting("gap", 5), 0, 24);
    hand_ = setting("hand", false);
    offhand_ = setting("offhand", false);
    below_ = std::clamp(setting("below", 100), 5, 100);
    amber_ = std::clamp(setting("amber", 50), 5, 95);
    red_ = std::clamp(setting("red", 22), 1, 95);
    place_.load(settings());
}

void ArmorHud::tick(uintptr_t player) {
    if (!enabled() || !player) return;
    const game::Ref me = equip::refOf(player);
    if (!equip::ready(me)) return;
    const int itemAt = sigs::cachedOffset<struct ArmorStackItem>("stack.item", 8);
    Pieces next{};
    int lowest = 101;
    auto take = [&](size_t slot, uintptr_t stack, bool always) {
        const uintptr_t item = stack ? mem::pointer(mem::pointer(stack + uintptr_t(itemAt))) : 0;
        if (!item) return;
        const auto left = equip::durability(stack);
        const bool wears = left.valid && left.max > 0;
        if (!wears && !always) return;
        std::string id = equip::itemId(item);
        if (id.empty() || id == "minecraft:air") return;
        if (wears) lowest = std::min(lowest, int(std::lround(100.0 * left.current / left.max)));
        next[slot] = {std::move(id), left.current, left.max, left.valid};
    };
    for (int i = 0; i < int(worn); i++) take(size_t(i), equip::armorStack(me, i), true);
    if (hand_) take(worn, world::carriedItem(player), false);
    if (offhand_) take(worn + 1, equip::offhandStack(me), false);
    static std::atomic<bool> told{false};
    if (auto first = std::ranges::find_if(next, [](const Piece& p) { return !p.id.empty(); }); first != next.end())
        logger::once(told, "armor hud: first piece read, {}", first->valid ? "with durability" : "without durability");
    if (!hasPieces_ || next != lastPieces_) {
        lastPieces_ = next;
        hasPieces_ = true;
        auto snap = std::make_shared<Pieces>(std::move(next));
        std::scoped_lock g(dataLock_);
        pieces_ = std::move(snap);
    }
    lowest_.store(lowest, std::memory_order_relaxed);
    seenAt_.store(GetTickCount64(), std::memory_order_relaxed);
}

bool ArmorHud::draws() const {
    const int below = below_.load(std::memory_order_relaxed);
    if (below < 100 && lowest_.load(std::memory_order_relaxed) > below) return false;
    return place_.visible() && GetTickCount64() - seenAt_.load(std::memory_order_relaxed) < 1500;
}

ArmorHud::Sizes ArmorHud::sizes(float k) const {
    const look::Look& l = place_.face();
    const int mode = mode_;
    const bool across = layout_ == 1;
    Sizes z{};
    z.icon = std::round(24.f * k);
    z.pad = l.boxAlpha > 0 ? std::round(8.f * k * float(l.room) / 100.f) : 0.f;
    z.gap = std::round(float(gap_) * k);
    z.bar = showBar_ ? std::max(2.f, std::round(2.5f * k)) : 0.f;
    z.type = look::figures(l, 14.f * k * l.grown * place_.numberMul());
    z.text = mode ? look::width(z.type, mode == 1 ? "100%" : "0000") : 0.f;
    const float digits = z.type.base - z.type.top, under = z.bar > 0.f ? z.bar + std::round(2.f * k) : 0.f;
    if (across) z.cell = {std::max(z.icon, z.text), z.icon + under + (mode ? digits + std::round(4.f * k) : 0.f)};
    else z.cell = {z.icon + (mode ? std::round(8.f * k) + z.text : 0.f), z.icon + under};
    return z;
}

int ArmorHud::cells(const Pieces& list) {
    int extra = 0;
    for (size_t i = worn; i < slots; i++) extra += !list[i].id.empty();
    const bool armor = std::any_of(list.begin(), list.begin() + worn, [](const Piece& p) { return !p.id.empty(); });
    return (armor ? int(worn) : 0) + extra;
}

ImVec2 ArmorHud::room(float k, int cells) const {
    const Sizes z = sizes(k);
    const bool across = layout_ == 1;
    const float n = float(cells), gap = across ? z.gap + std::round(3.f * k) : z.gap;
    return {std::round(z.pad * 2.f + z.cell.x * (across ? n : 1.f) + (across ? gap * (n - 1.f) : 0.f)),
            std::round(z.pad * 2.f + z.cell.y * (across ? 1.f : n) + (across ? 0.f : gap * (n - 1.f)))};
}

ImVec2 ArmorHud::measure(float k) const { return room(k, int(worn) + hand_ + offhand_); }

std::shared_ptr<const ArmorHud::Pieces> ArmorHud::livePieces() const {
    std::scoped_lock g(dataLock_);
    return pieces_;
}

ArmorHud::Pieces ArmorHud::pieces(bool sample) const {
    if (!sample) {
        auto snap = livePieces();
        return snap ? *snap : Pieces{};
    }
    Pieces list{Piece{"minecraft:netherite_helmet", 370, 407, true}, Piece{"minecraft:netherite_chestplate", 495, 592, true},
                Piece{"minecraft:netherite_leggings", 240, 555, true}, Piece{"minecraft:netherite_boots", 88, 481, true}};
    if (hand_) list[worn] = {"minecraft:netherite_sword", 1490, 2031, true};
    if (offhand_) list[worn + 1] = {"minecraft:shield", 210, 336, true};
    return list;
}

ImVec2 ArmorHud::spot(ImVec2 size) const {
    const ImVec2 view = ImGui::GetIO().DisplaySize;
    return {std::floor(view.x - size.x - look::margin()), std::floor(view.y - size.y - look::margin())};
}

void ArmorHud::paint(ImDrawList* d, ImVec2 at, float k, float alpha, const Pieces& list) const {
    const int count = cells(list);
    if (!count) return;

    const look::Look& l = place_.face();
    const Sizes z = sizes(k);
    const ImVec2 size = room(k, count);
    const bool across = layout_ == 1;
    const int mode = mode_, color = color_;
    look::Box box{at, at + size};
    box.round = 1.2f;
    box.right = at.x + size.x * 0.5f > hud::middle().x;
    if (l.boxAlpha > 0) look::box(d, l, box, k, alpha);
    const float step = across ? z.cell.x + z.gap + std::round(3.f * k) : z.cell.y + z.gap;
    const bool armor = count >= int(worn);
    int place = 0;
    for (size_t i = 0; i < slots; i++) {
        const Piece& p = list[i];
        if (p.id.empty()) {
            place += armor && i < worn;
            continue;
        }
        const float along = step * float(place++);
        const ImVec2 cell = at + ImVec2{z.pad, z.pad} + (across ? ImVec2{along, 0.f} : ImVec2{0.f, along});
        const ImVec2 icon{across ? std::round(cell.x + (z.cell.x - z.icon) * 0.5f) : cell.x, cell.y};
        if (l.tiles) {
            const ImVec2 rim{std::round(2.f * k), std::round(2.f * k)};
            look::slot(d, l, icon - rim, icon + ImVec2{z.icon, z.icon} + rim, k, alpha);
        }
        icons::drawById(d, p.id, icon, z.icon, alpha);
        if (!p.valid || p.max <= 0) continue;
        const float share = std::clamp(float(p.cur) / float(p.max), 0.f, 1.f), low = icon.y + z.icon + std::round(k);
        if (z.bar > 0.f) look::meter(d, l, {icon.x, low}, {icon.x + z.icon, low + z.bar}, share, stateOf(share), alpha);
        if (!mode) continue;
        char buf[16];
        std::string_view text;
        if (mode == 1) {
            auto [end, ec] = std::to_chars(buf, buf + sizeof(buf) - 1, int(std::lround(share * 100.f)));
            if (ec == std::errc{}) {
                *end++ = '%';
                text = {buf, size_t(end - buf)};
            }
        } else {
            auto [end, ec] = std::to_chars(buf, buf + sizeof(buf), p.cur);
            if (ec == std::errc{}) text = {buf, size_t(end - buf)};
        }
        const ImU32 ink = color == 1 ? look::ink(l, l.boxAlpha > 0) : look::legible(l, l.boxAlpha > 0, color == 2 ? theme::accent2(1.f) : color == 3 ? theme::rgba(own_.rgb(), 1.f) : stateOf(share));
        const float w = look::width(z.type, text), digits = z.type.base - z.type.top;
        const ImVec2 spot = across ? ImVec2{cell.x + (z.cell.x - w) * 0.5f, cell.y + z.cell.y - digits * 0.5f} : ImVec2{icon.x + z.icon + std::round(8.f * k) + z.text - w, icon.y + z.icon * 0.5f};
        look::put(d, l, z.type, spot, ink, text, k, alpha);
    }
}

void ArmorHud::onFrame(ImDrawList* draw) {
    if (!draws()) return;
    static const Pieces emptyPieces{};
    float k = place_.scale();
    const auto snap = livePieces();
    const Pieces& list = snap ? *snap : emptyPieces;
    const ImVec2 full = measure(k), size = room(k, std::max(1, cells(list)));
    ImVec2 at = place_.at(full, spot(full));
    const ImVec2 middle = at + full * 0.5f;
    if (middle.x > hud::middle().x) at.x += full.x - size.x;
    if (middle.y > hud::middle().y) at.y += full.y - size.y;
    int from = draw->VtxBuffer.Size;
    paint(draw, at, k, 1.f, list);
    hud::dim(draw, from, place_.opacity);
}

void ArmorHud::drawText() {
    pick("Arrangement", "layout", ahLayouts, layout_);
    number("Gap between the pieces", gap_, "gap", 0, 24, "%d px", nullptr, &place_);
    theme::heading("Text");
    pick("Number", "mode", ahModes, mode_);
    if (mode_) ink("Number color", "color", colors, color_, own_);
}

void ArmorHud::drawSettings() {
    theme::heading("Show");
    flag("Show durability bar", showBar_, "showBar");
    flag("Tool or weapon in your hand", hand_, "hand");
    flag("Shield or tool in your offhand", offhand_, "offhand");
    number("Show from", below_, "below", 5, 100, "%d %%", "Hidden until a piece has this much durability left or less. 100 % shows it always.");
}

void ArmorHud::drawRare() {
    number("Yellow below", amber_, "amber", 5, 95, "%d %%", nullptr, &place_);
    number("Red below", red_, "red", 1, 95, "%d %%", nullptr, &place_);
}

static const i18n::Entry german[] = {
    {"Your armor with its durability.", "Deine Rüstung mit Haltbarkeit."},
    {"Vertical", "Vertikal"},
    {"Horizontal", "Horizontal"},
    {"Percent", "Prozent"},
    {"Points", "Punkte"},
    {"Show durability bar", "Haltbarkeitsbalken zeigen"},
    {"Gap between the pieces", "Abstand zwischen den Teilen"},
    {"By durability", "Nach Haltbarkeit"},
    {"Tool or weapon in your hand", "Werkzeug oder Waffe in der Hand"},
    {"Shield or tool in your offhand", "Schild oder Werkzeug in der Offhand"},
    {"Show from", "Zeigen ab"},
    {"Your armor with Minecraft's own icons and how worn it is, if you like with the tool in your hand and your offhand.",
     "Deine Rüstung mit Minecrafts eigenen Icons und ihrer Abnutzung, auf Wunsch mit dem Werkzeug in deiner Hand und der "
     "Offhand."},
    {"No number", "Keine Zahl"},
    {"Hidden until a piece has this much durability left or less. 100 % shows it always.",
     "Bleibt weg, bis ein Teil nur noch so viel Haltbarkeit hat. 100 % zeigt sie immer."},
    {"Colors", "Farben"},
    {"Yellow below", "Gelb unter"},
    {"Red below", "Rot unter"},
};
static const i18n::Table table(german);
