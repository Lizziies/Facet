#include "DurabilityWarn.hpp"
#include "ItemIcons.hpp"
#include "ItemNames.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Equipment.hpp"
#include "game/Memory.hpp"
#include "game/World.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace {
constexpr const char* details[] = {"Points and percent", "Points", "Percent"};
}

DurabilityWarn::DurabilityWarn()
    : Module("Durability Warning",
             "A card with the item and how much is left of it, before your armor or what you hold breaks. With a sound if you "
             "like.") {
    present("Durability Warning", "HUD", "durability", "Warns you before something breaks.");
    hud::add({this, &place_, [this](float k) { return measure(k); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, alpha, true); }});
    world::onTick([this](uintptr_t player) { tick(player); }, "Durability Warning tick");
}

bool DurabilityWarn::available() const { return world::hooked(); }

void DurabilityWarn::onEnable() { icons::needIcons(icons::DurabilityUse, true); }

void DurabilityWarn::onDisable() { icons::needIcons(icons::DurabilityUse, false); }

void DurabilityWarn::readSettings() {
    threshold_ = std::clamp(setting("threshold", 20), 5, 50);
    checkArmor_ = setting("armor", true);
    checkHand_ = setting("hand", true);
    sound_ = setting("sound", true);
    pulse_ = setting("pulse", true);
    checkOffhand_ = setting("offhand", true);
    repeat_ = std::clamp(setting("repeat", 0), 0, 60);
    stay_ = std::clamp(setting("stay", 0), 0, 30);
    detail_ = std::clamp(setting("detail", 0), 0, int(std::size(details)) - 1);
    critical_ = std::clamp(setting("critical", 10), 1, 50);
    icon_ = setting("icon", true);
    name_ = setting("name", true);
    chime_.read(settings());
    if (sound_) chime_.prepare();
    place_.load(settings());
}

void DurabilityWarn::tick(uintptr_t player) {
    if (!enabled() || !player) return;
    seenAt_.store(GetTickCount64(), std::memory_order_relaxed);
    game::Ref me = equip::refOf(player);
    int itemAt = sigs::cachedOffset<struct DurStackItem>("stack.item", 8);
    int thresh = threshold_.load(std::memory_order_relaxed);

    Alert worst{};
    bool checked = false;
    auto inspect = [&](uintptr_t stack) {
        if (!stack) return;
        auto dur = equip::durability(stack);
        if (!dur.valid || dur.max <= 0) return;
        checked = true;
        int pct = int(std::lround(100.0 * double(dur.current) / double(dur.max)));
        if (pct > thresh) return;
        if (!worst.active || pct < worst.percent) {
            uintptr_t it = mem::pointer(mem::pointer(stack + uintptr_t(itemAt)));
            std::string id = it ? equip::itemId(it) : std::string();
            worst = {id, itemnames::english(id), dur.current, dur.max, pct, true};
        }
    };

    if (checkArmor_ && equip::ready(me)) {
        for (int i = 0; i < 4; i++) inspect(equip::armorStack(me, i));
    }
    if (checkHand_) inspect(world::carriedItem(player));
    if (checkOffhand_ && equip::ready(me)) inspect(equip::offhandStack(me));

    bool ring = false;
    {
        std::scoped_lock g(alertLock_);
        const ULONGLONG now = GetTickCount64();
        const bool fresh = worst.active && (!alert_.active || alert_.itemId != worst.itemId);
        if (fresh || (worst.active && worst.percent < alert_.percent)) news_ = now;
        const uint64_t again = uint64_t(repeat_.load(std::memory_order_relaxed)) * 1000;
        if (worst.active && now - lastChimeAt_ > 4000 && (fresh || (again && now - lastChimeAt_ >= again))) {
            lastChimeAt_ = now;
            ring = true;
        }
        alert_ = std::move(worst);
        alertActive_.store(alert_.active, std::memory_order_release);
        newsAt_.store(news_, std::memory_order_relaxed);
    }
    if (ring && sound_) chime_.play();
    static std::atomic<bool> told{false};
    if (checked) logger::once(told, "durability warning: durability read");
}

bool DurabilityWarn::draws() const {
    if (!place_.visible() || !alertActive_.load(std::memory_order_acquire)) return false;
    const ULONGLONG now = GetTickCount64();
    if (now - seenAt_.load(std::memory_order_relaxed) > 1500) return false;
    const uint64_t stay = uint64_t(stay_.load(std::memory_order_relaxed)) * 1000;
    return !stay || now - newsAt_.load(std::memory_order_relaxed) < stay;
}

// the sample shows the piece that is about to break when there is one, so it always fits the box measured for it
DurabilityWarn::Alert DurabilityWarn::shown() const {
    {
        std::scoped_lock g(alertLock_);
        if (alert_.active) return alert_;
    }
    return {"minecraft:netherite_helmet", "Netherite Helmet", 42, 407, 10, true};
}

DurabilityWarn::Sizes DurabilityWarn::sizes(float k, const Alert& a) const {
    const look::Look& l = place_.face();
    const float room = l.boxAlpha > 0 ? float(l.room) / 100.f : 0.f;
    Sizes z{look::title(l, 15.f * k * l.grown * place_.textMul()), look::figures(l, 12.5f * k * l.grown * place_.numberMul())};
    if (name_) z.top = i18n::fmt("{} low!", i18n::tr(a.label.c_str()));
    const std::string points = std::to_string(a.current) + " / " + std::to_string(a.max), share = std::to_string(a.percent) + " %";
    const int detail = detail_;
    z.sub = detail == 1 ? points : detail == 2 ? share : points + "  " + share;
    z.icon = icon_ ? std::round(28.f * k) : 0.f;
    z.padX = std::round(14.f * k * room);
    z.padY = std::round(9.f * k * room);
    z.gap = icon_ ? std::round(10.f * k) : 0.f;
    z.between = name_ ? std::round(7.f * k) : 0.f;
    return z;
}

ImVec2 DurabilityWarn::room(const Sizes& z) {
    const float text = (z.top.empty() ? 0.f : z.title.base - z.title.top) + z.between + z.count.base - z.count.top;
    return {std::round(z.padX * 2.f + z.icon + z.gap + std::max(look::width(z.title, z.top), look::width(z.count, z.sub))), std::round(z.padY * 2.f + std::max(z.icon, text))};
}

ImVec2 DurabilityWarn::measure(float k) const { return room(sizes(k, shown())); }

ImVec2 DurabilityWarn::spot(ImVec2 size) const {
    ImVec2 view = ImGui::GetIO().DisplaySize;
    return {std::floor((view.x - size.x) * 0.5f), std::floor(view.y * 0.76f - size.y * 0.5f)};
}

void DurabilityWarn::paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool sample) const {
    if (!sample && !draws()) return;
    paintAlert(d, at, k, alpha, shown());
}

void DurabilityWarn::paintAlert(ImDrawList* d, ImVec2 at, float k, float alpha, const Alert& a) const {
    const look::Look& l = place_.face();
    const Sizes z = sizes(k, a);
    const ImVec2 size = room(z);
    const bool boxed = l.boxAlpha > 0;
    const bool urgent = a.percent <= critical_;
    const ImU32 state = urgent ? theme::bad(1.f) : theme::amber(1.f);
    const float beat = pulse_ && urgent ? 0.62f + 0.38f * std::sin(float(ImGui::GetTime()) * 6.f) : 1.f;
    look::Box box{at, at + size};
    box.tone = look::mix(look::rim(l), state, beat);
    if (boxed) look::box(d, l, box, k, alpha);

    const ImVec2 icon{at.x + z.padX, std::round(at.y + (size.y - z.icon) * 0.5f)};
    if (z.icon > 0.f) icons::drawById(d, a.itemId, icon, z.icon, alpha);
    const float x = icon.x + z.icon + z.gap, high = z.top.empty() ? 0.f : z.title.base - z.title.top, low = z.count.base - z.count.top;
    const float top = std::round(at.y + (size.y - high - z.between - low) * 0.5f);
    if (!z.top.empty()) look::put(d, l, z.title, {x, top + high * 0.5f}, look::legible(l, boxed, state), z.top, k, alpha);
    look::put(d, l, z.count, {x, top + high + z.between + low * 0.5f}, z.top.empty() ? look::legible(l, boxed, state) : look::ink(l, boxed), z.sub, k, alpha);
}

void DurabilityWarn::onFrame(ImDrawList* draw) {
    if (!draws()) return;
    float k = place_.scale();
    const Alert a = shown();
    const ImVec2 size = room(sizes(k, a));
    int from = draw->VtxBuffer.Size;
    paintAlert(draw, place_.at(size, spot(size)), k, 1.f, a);
    hud::dim(draw, from, place_.opacity);
}

void DurabilityWarn::drawSettings() {
    theme::heading("Alert");
    number("Warn below", threshold_, "threshold", 5, 50, "%d %%");
    flag("Watch worn armor", checkArmor_, "armor");
    flag("Watch held tool / weapon", checkHand_, "hand");
    flag("Watch the offhand", checkOffhand_, "offhand");

    theme::heading("Sound");
    flag("Play alert sound", sound_, "sound");
    if (sound_ && chime_.draw(settings())) saved();

    theme::heading("Card");
    flag("Icon", icon_, "icon");
    flag("Name", name_, "name");
    pick(nullptr, "detail", details, detail_);
}

void DurabilityWarn::drawRare() {
    number("Red below", critical_, "critical", 1, 50, "%d %%");
    flag("Pulse", pulse_, "pulse", "Only while it is red.");
    number("Hide after", stay_, "stay", 0, 30, stay_ ? "%d s" : "Never", "It comes back with every percent lost.");
    if (sound_) number("Repeat every", repeat_, "repeat", 0, 60, repeat_ ? "%d s" : "Once");
}

static const i18n::Entry german[] = {
    {"Warns you before something breaks.", "Warnt, bevor etwas kaputtgeht."},
    {"Alert", "Warnung"},
    {"Pulse", "Pulsieren"},
    {"Warn below", "Warnen unter"},
    {"Watch worn armor", "Getragene Rüstung überwachen"},
    {"Watch held tool / weapon", "Gehaltenes Werkzeug / Waffe überwachen"},
    {"Play alert sound", "Warnton abspielen"},
    {"{} low!", "{} fast kaputt!"},
    {"Watch the offhand", "Offhand überwachen"},
    {"Card", "Karte"},
    {"Points and percent", "Punkte und Prozent"},
    {"Hide after", "Karte ausblenden nach"},
    {"Repeat every", "Wiederholen alle"},
    {"A card with the item and how much is left of it, before your armor or what you hold breaks. With a sound if you like.",
     "Eine Karte mit dem Item und seiner restlichen Haltbarkeit, bevor deine Rüstung oder das, was du hältst, kaputtgeht. Auf "
     "Wunsch mit Ton."},
    {"Red below", "Rot unter"},
    {"Only while it is red.", "Nur solange sie rot ist."},
    {"It comes back with every percent lost.", "Sie kommt mit jedem verlorenen Prozent wieder."},
    {"Never", "Nie"},
    {"Once", "Einmal"},
};
static const i18n::Table table(german);
