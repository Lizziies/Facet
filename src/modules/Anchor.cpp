#include "Anchor.hpp"
#include "Scene.hpp"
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

float approach(float from, float to, float step) { return from < to ? std::min(to, from + step) : std::max(to, from - step); }

struct Metrics {
    look::Type count;
    float padX, padY, pipW, pipH, space, gap, pips, number;
};

Metrics metrics(const hud::Place& place, float k, bool bar, bool digits) {
    const look::Look& l = place.face();
    const float room = l.boxAlpha > 0 ? float(l.room) / 100.f : 0.f;
    Metrics m{look::figures(l, 17.f * k * l.grown * place.numberMul())};
    m.padX = std::round(13.f * k * room);
    m.padY = std::round(8.f * k * room);
    m.pipW = std::round(18.f * k);
    m.pipH = std::round(10.f * k);
    m.space = std::round(4.f * k);
    m.gap = bar && digits ? std::round(11.f * k) : 0.f;
    m.pips = bar ? m.pipW * fullCharge + m.space * (fullCharge - 1) : 0.f;
    m.number = digits ? look::width(m.count, "4/4") : 0.f;
    return m;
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
             "Shows how charged the anchor you look at is, from 0 to 4 glowstone, so you know mid-fight whether it's ready.") {
    present("Anchor Charge", "Crystal", "anchor", "How charged the anchor is.");
    world::onTick([this](uintptr_t player) { tick(player); }, "Anchor Charge tick");
    hud::add({this, &place_, [this](float k) { return measure(k); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, 3.f, 3, alpha, 0.f); }});
}

void AnchorCharge::readSettings() {
    gap_ = std::clamp(setting("gap", 34), 10, 200);
    warn_ = setting("warn", true);
    blast_ = std::clamp(setting("blast", 6), 2, 10);
    guard_ = setting("glowstoneGuard", false);
    bar_ = setting("bar", true);
    digits_ = setting("number", true);
    if (!bar_ && !digits_) bar_ = true;
    hideEmpty_ = setting("hideEmpty", false);
    glow_ = setting("fullGlow", true);
    says_ = setting("warnText", true);
    color_ = std::clamp(setting("color", 0), 0, theme::paletteOwn);
    fullColor_ = std::clamp(setting("fullColor", 0), 0, theme::paletteOwn);
    own_.load(settings(), "colorCustom");
    fullOwn_.load(settings(), "fullColorCustom");
    place_.load(settings());
}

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
    uintptr_t item = stack ? mem::pointer(mem::pointer(stack + sigs::cachedOffset<struct AnchorStackItem>("stack.item", 8))) : 0;
    return item && equip::itemId(item) == "minecraft:glowstone";
}

bool AnchorCharge::available() const { return world::blocksReadable(); }

bool AnchorCharge::draws() const { return place_.visible() && (fade_ > 0.f || current() >= 0); }

void AnchorCharge::onDisable() {
    input::holdUse(false);
    charge_ = -1;
    seen_ = 0;
    close_ = false;
    fade_ = 0.f;
}

void AnchorCharge::tick(uintptr_t player) {
    if (!enabled() || client::unloading()) return;
    int id = sigs::cachedOffset<struct AnchorStateCharge>("state.anchorCharge");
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
    const Metrics m = metrics(place_, k, bar_, digits_);
    const float tall = std::max(bar_ ? m.pipH : 0.f, digits_ ? m.count.base - m.count.top : 0.f);
    return {std::round(m.padX * 2.f + m.pips + m.gap + m.number), std::round(tall + m.padY * 2.f)};
}

void AnchorCharge::paint(ImDrawList* d, ImVec2 at, float k, float fill, int charge, float alpha, float danger) const {
    const look::Look& l = place_.face();
    const Metrics m = metrics(place_, k, bar_, digits_);
    const ImVec2 size = measure(k);
    const ImU32 lamp = look::mix(theme::hue(color_, own_, 1.f), theme::hue(fullColor_, fullOwn_, 1.f), charge == fullCharge ? 1.f : 0.f);
    const float a = alpha * alpha * (3.f - 2.f * alpha), full = std::clamp(fill - float(fullCharge - 1), 0.f, 1.f);
    const bool boxed = l.boxAlpha > 0;
    look::Box box{at, at + size};
    box.flash = glow_ ? full : 0.f;
    if (fullColor_ > 0) box.hue = lamp;
    if (danger > 0.f) box.tone = look::mix(theme::accent(1.f), theme::bad(1.f), danger);
    if (boxed) look::box(d, l, box, k, a);
    const float mid = std::round(at.y + size.y * 0.5f), top = std::round(mid - m.pipH * 0.5f);
    for (int i = 0; bar_ && i < fullCharge; i++) {
        const ImVec2 p{std::round(at.x + m.padX) + float(i) * (m.pipW + m.space), top}, q{p.x + m.pipW, p.y + m.pipH};
        const float lit = std::clamp(fill - float(i), 0.f, 1.f);
        look::shape(d, l, p, q, look::fade(look::mix(look::hollow(l, boxed), lamp, lit), a), k, 0.5f);
    }
    if (digits_) {
        const ImU32 ready = fullColor_ > 0 ? lamp : color_ > 0 ? theme::hue(color_, own_, 1.f) : theme::accent2(1.f);
        const ImU32 ink = charge == 0 ? look::quiet(l, boxed) : charge == fullCharge ? look::legible(l, boxed, ready) : look::ink(l, boxed);
        look::put(d, l, m.count, {at.x + m.padX + m.pips + m.gap, mid}, ink, std::format("{}/{}", charge, fullCharge), k, a);
    }
    if (danger <= 0.f || !says_) return;
    const look::Type type = look::title(l, 13.f * k);
    look::Look warn = l;
    if (warn.textShadow == look::NoShadow) warn.textShadow = look::SoftShadow;
    const char* warning = i18n::tr("Too close");
    look::put(d, warn, type, {at.x + (size.x - look::width(type, warning)) * 0.5f, at.y + size.y + std::round(12.f * k)}, theme::bad(1.f), warning, k, a * danger);
}

void AnchorCharge::onFrame(ImDrawList* draw) {
    if (!place_.visible()) return;
    int charge = current();
    if (charge == 0 && hideEmpty_) charge = -1;
    float dt = ImGui::GetIO().DeltaTime;
    fade_ = approach(fade_, charge >= 0 ? 1.f : 0.f, dt / 0.12f);
    if (charge >= 0) last_ = charge;
    if (fade_ <= 0.f) return;
    fill_ += (float(last_) - fill_) * std::min(1.f, dt * 14.f);
    danger_ = approach(danger_, charge > 0 && close_ ? 1.f : 0.f, dt / 0.12f);
    float k = place_.scale();
    ImVec2 size = measure(k);
    int from = draw->VtxBuffer.Size;
    paint(draw, place_.at(size, spot(size)), k, fill_, last_, fade_, danger_);
    hud::dim(draw, from, place_.opacity);
}

// the menu covers the crosshair, so the picture walks through every charge, once from a safe distance and once too close
void AnchorCharge::preview() {
    const scene::Canvas c = scene::canvas(0.3f);
    if (!c.seen) return;
    const double now = ImGui::GetTime();
    const int demo = int(now / 0.9) % (fullCharge + 1);
    demoFill_ += (float(demo) - demoFill_) * std::min(1.f, ImGui::GetIO().DeltaTime * 14.f);
    const bool close = int(now / (0.9 * (fullCharge + 1))) % 2 == 1;
    scene::land(c.d, c.a, c.b, {0.5f, 0.5f}, 1.4f);
    const float k = c.unit * float(place_.size) / 100.f;
    const ImVec2 box = measure(k);
    const int from = c.d->VtxBuffer.Size;
    paint(c.d, {std::floor((c.a.x + c.b.x - box.x) * 0.5f), std::floor((c.a.y + c.b.y - box.y) * 0.5f)}, k, demoFill_, demo, 1.f,
          warn_ && close && demo == fullCharge ? 1.f : 0.f);
    hud::dim(c.d, from, place_.opacity);
}

void AnchorCharge::drawTop() {
    if (scene::placed()) preview();
}

void AnchorCharge::drawText() {
    if (!place_.moved())
        number("Distance to crosshair", gap_, "gap", 10, 200, "%d px", "The display sits under the crosshair until you move it.", &place_);
}

void AnchorCharge::drawSettings() {
    theme::heading("Charge");
    flag("Charge bar", bar_, "bar", nullptr, digits_);
    flag("Number", digits_, "number", nullptr, bar_);
    tint("Color of the charge", "color", theme::palette, color_, own_);
    theme::Swatch full[std::size(theme::palette)];
    std::copy(std::begin(theme::palette), std::end(theme::palette), full);
    full[0].name = "No color of its own";
    tint("Color when full", "fullColor", full, fullColor_, fullOwn_);

    theme::heading("Glowstone");
    const bool guardable = settable(world::blocksReadable());
    if (flag("Glowstone only on anchors", guard_, "glowstoneGuard", nullptr, guardable) && !guard_) input::holdUse(false);
    theme::hint(guardable ? "With glowstone in hand, a right click off an anchor does nothing, as if you hadn't clicked. Turn it off to build with glowstone."
                          : "Not available on this Minecraft version.");
    if (guard_) theme::live("Stray glowstone stopped", std::to_string(input::heldUses()));
    const int charge = current();
    theme::live("In sight", charge >= 0 ? i18n::fmt("Anchor {}/{}", charge, fullCharge) : i18n::tr("no anchor"));

    theme::heading("Too close");
    flag("Warn when I'm too close", warn_, "warn", "The edge turns red when a charged anchor is within blast range.");
    if (warn_) {
        number("Too close below", blast_, "blast", 2, 10, "%d blocks");
        flag("Say it in words too", says_, "warnText");
    }
}

void AnchorCharge::drawRare() {
    flag("Light up when full", glow_, "fullGlow");
    flag("Hide empty anchors", hideEmpty_, "hideEmpty");
}

static const i18n::Entry german[] = {
    {"How charged the anchor is.", "Wie voll der Anker geladen ist."},
    {"Distance to crosshair", "Abstand zum Fadenkreuz"},
    {"In sight", "Im Blick"},
    {"Warn when I'm too close", "Warnen, wenn ich zu nah bin"},
    {"Too close below", "Zu nah unter"},
    {"%d blocks", "%d Blöcke"},
    {"The edge turns red when a charged anchor is within blast range.",
     "Der Rand wird rot, wenn ein geladener Anker in Explosionsreichweite ist."},
    {"Too close", "Zu nah"},
    {"Glowstone only on anchors", "Glowstone nur auf Anker"},
    {"Not available on this Minecraft version.", "Auf dieser Minecraft-Version nicht verfügbar."},
    {"Stray glowstone stopped", "Danebengeklickter Glowstone gestoppt"},
    {"Anchor {}/{}", "Anker {}/{}"},
    {"no anchor", "kein Anker"},
    {"Shows how charged the anchor you look at is, from 0 to 4 glowstone, so you know mid-fight whether it's ready.",
     "Zeigt, wie voll der Anker geladen ist, auf den du schaust, von 0 bis 4 Glowstone. So weißt du mitten im Kampf, ob er "
     "bereit ist."},
    {"Charge", "Ladung"},
    {"Charge bar", "Ladebalken"},
    {"Number", "Zahl"},
    {"Color of the charge", "Farbe der Ladung"},
    {"Color when full", "Farbe, wenn er voll ist"},
    {"No color of its own", "Keine eigene Farbe"},
    {"Light up when full", "Aufleuchten, wenn er voll ist"},
    {"Hide empty anchors", "Leere Anker ausblenden"},
    {"The display sits under the crosshair until you move it.", "Die Anzeige sitzt unter dem Fadenkreuz, bis du sie verschiebst."},
    {"Say it in words too", "Auch als Text zeigen"},
    {"With glowstone in hand, a right click off an anchor does nothing, as if you hadn't clicked. Turn it off to build with "
     "glowstone.",
     "Mit Glowstone in der Hand macht ein Rechtsklick neben einen Anker nichts, als hättest du nicht geklickt. Zum Bauen mit "
     "Glowstone schalte es aus."},
};
static const i18n::Table table(german);
