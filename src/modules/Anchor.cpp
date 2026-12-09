#include "Anchor.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Equipment.hpp"
#include "game/Game.hpp"
#include "game/Memory.hpp"
#include "game/World.hpp"
#include "hook/Input.hpp"
#include "sig/Sigs.hpp"
#include "ui/Hud.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace {

constexpr int fullCharge = 4;
// the client picks a new block every frame but this is read once per tick; older than this means no tick came
constexpr ULONGLONG staleMs = 300;

ImU32 blend(ImU32 a, ImU32 b, float t) {
    ImVec4 x = ImGui::ColorConvertU32ToFloat4(a), y = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32({x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t, x.w + (y.w - x.w) * t});
}

float approach(float from, float to, float step) { return from < to ? std::min(to, from + step) : std::max(to, from - step); }

struct Metrics {
    float padX, padY, pipW, pipH, space, round, gap, textSize;
};

Metrics metrics(float k) {
    return {11.f * k, 5.f * k, std::round(15.f * k), std::round(8.f * k), std::round(3.f * k), 2.f * k, 9.f * k, 15.f * k};
}

// the anchor goes off from its block centre; the player's box centre is a good stand-in for where the blast hits
bool closeTo(uintptr_t player, const world::BlockPos& pos, float range) {
    float me[3];
    if (!game::center(equip::refOf(player), me)) return false;
    float dx = me[0] - (float(pos.x) + 0.5f), dy = me[1] - (float(pos.y) + 0.5f), dz = me[2] - (float(pos.z) + 0.5f);
    return dx * dx + dy * dy + dz * dz <= range * range;
}

}

AnchorCharge::AnchorCharge()
    : Module("Anchor Charge",
             "Shows under the crosshair how charged the anchor you're looking at is (0 to 4 glowstone). Even mid-fight "
             "you see right away if it's ready, without reading the texture. Facet only reads what your game already "
             "knows and sends nothing.") {
    present("Anchor Charge", "Crystal", "anchor", "How charged the anchor under your crosshair is.");
    size_ = std::clamp(setting("size", 100), 60, 200);
    gap_ = std::clamp(setting("gap", 34), 10, 200);
    warn_ = setting("warn", true);
    blast_ = std::clamp(setting("blast", 6), 2, 10);
    guard_ = setting("glowstoneGuard", false);
    place_.load(settings());
    world::onTick([this](uintptr_t player) { tick(player); });
    hud::add({"Anchor Charge", &place_, [this] { return available(); }, [this] { return enabled(); }, [this] { return scale(); }, [this](float k) { return measure(k); },
              [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, 3.f, 3, alpha, 0.f); },
              [this] {
                  place_.store(settings());
                  saved();
              }});
}

float AnchorCharge::scale() const { return ui::scale() * float(size_.load()) / 100.f; }

ImVec2 AnchorCharge::spot(ImVec2 size) const {
    auto& io = ImGui::GetIO();
    return {std::floor(io.DisplaySize.x * 0.5f - size.x * 0.5f), std::floor(io.DisplaySize.y * 0.5f + float(gap_.load()) * ui::scale())};
}

// Glowstone only goes into anchors. With glowstone in hand and the crosshair on any other block, the right button
// reads as up to the game, so the click simply doesn't happen and nothing is sent. Refusing the click inside the
// game's use-item call instead made the client retry it every frame, and the server placed every retry. Every
// block with the charge state is an anchor; a block that can't be read never holds the button.
bool AnchorCharge::stray(uintptr_t player, uintptr_t block, int charge) const {
    if (!guard_ || !block || charge >= 0) return false;
    uintptr_t stack = world::carriedItem(player);
    uintptr_t item = stack ? mem::pointer(mem::pointer(stack + sigs::offset("stack.item", 8))) : 0;
    return item && equip::itemId(item) == "minecraft:glowstone";
}

bool AnchorCharge::available() const { return world::blocksReadable(); }

bool AnchorCharge::draws() const { return fade_ > 0.f || current() >= 0; }

void AnchorCharge::onDisable() {
    input::holdUse(false);
    charge_ = -1;
    seen_ = 0;
    close_ = false;
    fade_ = 0.f;
}

void AnchorCharge::tick(uintptr_t player) {
    if (!enabled() || client::unloading()) return;
    int id = sigs::offset("state.anchorCharge");
    world::BlockPos pos;
    uintptr_t block = id >= 0 ? world::targetBlock(player, pos) : 0;
    int charge = block ? world::state(block, id) : -1;
    bool hold = charge <= fullCharge && stray(player, block, charge);
    input::holdUse(hold);
    if (hold && !holdLogged_) {
        holdLogged_ = true;
        logger::info("glowstone guard: glowstone in hand off an anchor, the right button is held back");
    }
    if (charge > fullCharge) {
        if (!logged_) logger::warn("anchor charge: read {}, more than an anchor holds, offsets look wrong", charge);
        logged_ = true;
        charge = -1;
    } else if (charge >= 0 && !logged_) {
        logger::info("anchor charge: first anchor in sight, charge {}", charge);
        logged_ = true;
    }
    close_ = charge > 0 && warn_ && closeTo(player, pos, float(blast_.load()));
    charge_ = charge;
    seen_ = GetTickCount64();
}

int AnchorCharge::current() const { return GetTickCount64() - seen_.load() > staleMs ? -1 : charge_.load(); }

ImVec2 AnchorCharge::measure(float k) const {
    Metrics m = metrics(k);
    ImVec2 text = theme::bold()->CalcTextSizeA(m.textSize, FLT_MAX, 0.f, "4/4");
    float pips = m.pipW * fullCharge + m.space * (fullCharge - 1);
    return {std::round(m.padX * 2.f + pips + m.gap + text.x), std::round(std::max(m.pipH, text.y) + m.padY * 2.f)};
}

void AnchorCharge::paint(ImDrawList* draw, ImVec2 p, float k, float fill, int charge, float alpha, float danger) const {
    Metrics m = metrics(k);
    ImVec2 size = measure(k), q{p.x + size.x, p.y + size.y};
    float a = alpha * alpha * (3.f - 2.f * alpha);
    float r = std::floor(size.y * 0.5f);
    float full = std::clamp(fill - float(fullCharge - 1), 0.f, 1.f);
    draw->AddRectFilled(p, q, theme::panel(0.86f * a), r);
    ImU32 edge = blend(blend(theme::muted(0.24f * a), theme::accent(0.85f * a), full), theme::bad(a), danger);
    draw->AddRect(p, q, edge, r, 0, 1.f + 0.5f * std::max(full, danger) * k);
    ImU32 empty = blend(theme::panel(a), theme::muted(a), 0.24f);
    float y = std::round(p.y + (size.y - m.pipH) * 0.5f);
    for (int i = 0; i < fullCharge; i++) {
        float x = std::round(p.x + m.padX) + float(i) * (m.pipW + m.space);
        float lit = std::clamp(fill - float(i), 0.f, 1.f);
        draw->AddRectFilled({x, y}, {x + m.pipW, y + m.pipH}, blend(empty, theme::accent(a), lit), m.round);
    }
    std::string label = std::format("{}/{}", charge, fullCharge);
    ImVec2 text = theme::bold()->CalcTextSizeA(m.textSize, FLT_MAX, 0.f, label.c_str());
    float pips = m.pipW * fullCharge + m.space * (fullCharge - 1);
    ImVec2 at{std::round(p.x + m.padX + pips + m.gap), std::round(p.y + (size.y - text.y) * 0.5f)};
    ImU32 ink = charge == 0 ? theme::muted(a) : charge == fullCharge ? theme::accent(a) : theme::text(a);
    draw->AddText(theme::bold(), m.textSize, at, ink, label.c_str());
    if (danger <= 0.f) return;
    const char* warning = i18n::tr("Too close");
    float warnSize = 12.f * k;
    ImVec2 w = theme::bold()->CalcTextSizeA(warnSize, FLT_MAX, 0.f, warning);
    draw->AddText(theme::bold(), warnSize, {std::round(p.x + (size.x - w.x) * 0.5f), std::round(q.y + 4.f * k)}, theme::bad(a * danger), warning);
}

void AnchorCharge::onFrame(ImDrawList* draw) {
    int charge = current();
    float dt = ImGui::GetIO().DeltaTime;
    fade_ = approach(fade_, charge >= 0 ? 1.f : 0.f, dt / 0.12f);
    if (charge >= 0) last_ = charge;
    if (fade_ <= 0.f) return;
    fill_ += (float(last_) - fill_) * std::min(1.f, dt * 14.f);
    danger_ = approach(danger_, charge > 0 && close_ ? 1.f : 0.f, dt / 0.12f);
    float k = scale();
    ImVec2 size = measure(k);
    int from = draw->VtxBuffer.Size;
    paint(draw, place_.at(size, spot(size)), k, fill_, last_, fade_, danger_);
    hud::dim(draw, from, place_.opacity);
}

void AnchorCharge::drawSettings() {
    int size = size_;
    if (theme::slider("Size", &size, 60, 200, "%d %%")) {
        size_ = size;
        settings()["size"] = size;
        saved();
    }
    int gap = gap_;
    if (!place_.moved() && theme::slider("Distance to crosshair", &gap, 10, 200, "%d px")) {
        gap_ = gap;
        settings()["gap"] = gap;
        saved();
    }
    if (hud::settings(place_)) {
        place_.store(settings());
        saved();
    }
    theme::hint("It shows up as soon as you look at an anchor and goes away when you look elsewhere.");
    bool warn = warn_;
    if (theme::toggleRow("Warn when I'm too close", warn)) {
        warn_ = !warn;
        settings()["warn"] = !warn;
        saved();
    }
    int blast = blast_;
    if (warn_ && theme::slider("Too close below", &blast, 2, 10, i18n::tr("%d blocks"))) {
        blast_ = blast;
        settings()["blast"] = blast;
        saved();
    }
    if (warn_) theme::hint("The edge turns red when a charged anchor is within blast range.");
    bool guard = guard_;
    bool guardable = world::blocksReadable();
    if (theme::toggleRow("Glowstone only on anchors", guard, guardable)) {
        guard_ = !guard;
        settings()["glowstoneGuard"] = !guard;
        if (guard) input::holdUse(false);
        saved();
    }
    theme::hint(guardable ? "With glowstone in hand, the right mouse button does nothing unless you aim at an anchor, as if you "
                            "hadn't clicked. So no glowstone lands next to it and nothing extra is sent. Turn it off to build "
                            "with glowstone."
                          : "Not available on this Minecraft version.");
    ImGui::Spacing();
    // the menu covers the crosshair, so the preview runs inside the page and walks through every charge
    float k = ui::scale() * float(size) / 100.f;
    ImVec2 box = measure(k);
    int demo = int(ImGui::GetTime() / 0.9) % (fullCharge + 1);
    demoFill_ += (float(demo) - demoFill_) * std::min(1.f, ImGui::GetIO().DeltaTime * 14.f);
    ImVec2 at = ImGui::GetCursorScreenPos();
    float width = ImGui::GetContentRegionAvail().x;
    bool second = int(ImGui::GetTime() / (0.9 * (fullCharge + 1))) % 2 == 1;
    float demoDanger = warn && second && demo == fullCharge ? 1.f : 0.f;
    ImDrawList* d = ImGui::GetWindowDrawList();
    int from = d->VtxBuffer.Size;
    paint(d, {std::floor(at.x + (width - box.x) * 0.5f), std::floor(at.y + 6.f * k)}, k, demoFill_, demo, 1.f, demoDanger);
    hud::dim(d, from, place_.opacity);
    ImGui::Dummy({width, box.y + 28.f * k});
    ImGui::Spacing();
    int charge = current();
    theme::stat("In sight", charge >= 0 ? i18n::fmt("Anchor {}/{}", charge, fullCharge) : i18n::tr("no anchor"));
    if (guard_) theme::stat("Stray glowstone stopped", std::to_string(input::heldUses()));
}

static const i18n::Entry german[] = {
    {"How charged the anchor under your crosshair is.", "Wie voll der Anker unter deinem Fadenkreuz geladen ist."},
    {"Shows under the crosshair how charged the anchor you're looking at is (0 to 4 glowstone). Even mid-fight "
     "you see right away if it's ready, without reading the texture. Facet only reads what your game already "
     "knows and sends nothing.",
     "Zeigt unter dem Fadenkreuz, wie weit der Anker geladen ist, auf den du gerade schaust (0 bis 4 Glowstone). So siehst "
     "du auch mitten im Kampf sofort, ob er schon geladen ist, ohne die Textur zu lesen. Facet liest nur, was dein Spiel "
     "ohnehin weiß, und sendet nichts."},
    {"Size", "Größe"},
    {"Distance to crosshair", "Abstand zum Fadenkreuz"},
    {"It shows up as soon as you look at an anchor and goes away when you look elsewhere.",
     "Die Anzeige erscheint, sobald du auf einen Anker schaust, und verschwindet wieder, wenn du wegschaust."},
    {"In sight", "Im Blick"},
    {"Warn when I'm too close", "Warnen, wenn ich zu nah bin"},
    {"Too close below", "Zu nah unter"},
    {"%d blocks", "%d Blöcke"},
    {"The edge turns red when a charged anchor is within blast range.",
     "Der Rand wird rot, wenn ein geladener Anker in Explosionsreichweite ist."},
    {"Too close", "Zu nah"},
    {"Glowstone only on anchors", "Glowstone nur auf Anker"},
    {"With glowstone in hand, the right mouse button does nothing unless you aim at an anchor, as if you "
     "hadn't clicked. So no glowstone lands next to it and nothing extra is sent. Turn it off to build "
     "with glowstone.",
     "Mit Glowstone in der Hand macht die rechte Maustaste nichts, solange du nicht auf einen Anker zielst, als hättest du "
     "nicht geklickt. So landet kein Glowstone daneben und es wird nichts extra gesendet. Zum Bauen mit Glowstone schalte es aus."},
    {"Not available on this Minecraft version.", "Auf dieser Minecraft-Version nicht verfügbar."},
    {"Stray glowstone stopped", "Danebengeklickter Glowstone gestoppt"},
    {"Anchor {}/{}", "Anker {}/{}"},
    {"no anchor", "kein Anker"},
};
static const i18n::Table table(german);
