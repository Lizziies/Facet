#include "EnemyTotem.hpp"
#include "ItemGlow.hpp"
#include "ItemIcons.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Equipment.hpp"
#include "game/World.hpp"
#include "hook/Input.hpp"
#include "ui/Hud.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <cmath>

namespace {

// read once per tick; older than this means no tick came (menu screen, world left)
constexpr ULONGLONG staleMs = 300;
// a lost totem stays on screen this long when the next one doesn't come
constexpr ULONGLONG warnMs = 20000;

float approach(float from, float to, float step) { return from < to ? std::min(to, from + step) : std::max(to, from - step); }

float ease(float t) { return t * t * (3.f - 2.f * t); }

const char* label(bool totem) { return totem ? "Totem" : "No totem"; }

// the real icon from the player's pack, once a totem has been in a slot; until then the text stands alone
float iconSide(float k) { return icons::texture(ItemGlow::Totem) ? std::round(18.f * k) : 0.f; }

void totemIcon(ImDrawList* draw, ImVec2 p, float side, ImU32 strike, float alpha, bool crossed, float k) {
    if (side <= 0.f) return;
    theme::pixelImage(draw, icons::texture(ItemGlow::Totem), p, {p.x + side, p.y + side}, alpha);
    if (crossed) draw->AddLine({p.x + side * 0.15f, p.y + side * 0.85f}, {p.x + side * 0.85f, p.y + side * 0.15f}, strike, 1.5f * k);
}

}

EnemyTotem::EnemyTotem()
    : Module("Enemy Totem",
             "Shows above the crosshair if the player you fight has a totem in their offhand. When it's gone, the next "
             "pop kills. Facet only reads what your game already shows you and sends nothing.") {
    present("Totem Tracker", "Totem", "tracker", "Shows if your opponent still holds a totem.");
    auto& s = settings();
    nearest_ = config::read(s, "nearest", true);
    range_ = std::clamp(config::read(s, "range", 8), 3, 16);
    size_ = std::clamp(config::read(s, "size", 100), 60, 200);
    gap_ = std::clamp(config::read(s, "gap", 40), 10, 200);
    place_.load(s);
    world::onTick([this](uintptr_t player) { tick(player); });
    hud::add({"Totem Tracker", &place_, [this] { return available(); }, [this] { return enabled(); }, [this] { return scale(); },
              [this](float k) { return measure(k, true); }, [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, true, alpha, 0.f); },
              [this] {
                  place_.store(settings());
                  saved();
              }});
}

float EnemyTotem::scale() const { return ui::scale() * float(size_.load()) / 100.f; }

ImVec2 EnemyTotem::spot(ImVec2 size) const {
    auto& io = ImGui::GetIO();
    return {std::floor(io.DisplaySize.x * 0.5f - size.x * 0.5f), std::floor(io.DisplaySize.y * 0.5f - float(gap_.load()) * ui::scale() - size.y)};
}

bool EnemyTotem::available() const { return world::hooked() && equip::usable(); }

bool EnemyTotem::draws() const { return fade_ > 0.f || current().state >= 0; }

void EnemyTotem::onDisable() {
    snap_.store(0, std::memory_order_release);
    seen_.store(0, std::memory_order_release);
    fade_ = 0.f;
    flash_ = 0.f;
    shown_ = -1;
    shownTarget_ = 0;
}

void EnemyTotem::tick(uintptr_t player) {
    if (!enabled()) return;
    game::Ref self = equip::refOf(player);
    if (!equip::ready(self)) {
        snap_.store(0, std::memory_order_release);
        return;
    }
    game::Ref target = equip::targetPlayer(player);
    if (!target.registry && nearest_) {
        auto around = equip::playersNear(self, float(range_.load()));
        if (!around.empty()) target = around.front().ref;
    }
    int state = -1;
    if (target.registry) {
        equip::Hand h = equip::offhand(target);
        if (h != equip::Hand::Unknown) state = h == equip::Hand::Totem ? 1 : 0;
    }
    if (state >= 0 && !logged_) {
        logged_ = true;
        logger::info("enemy totem: first player read, offhand {}", state ? "totem" : "no totem");
    }
    uint64_t packed = (uint64_t(target.id) << 32) | uint32_t(state + 1);
    snap_.store(packed, std::memory_order_release);
    seen_.store(GetTickCount64(), std::memory_order_release);
}

EnemyTotem::Snap EnemyTotem::current() const {
    ULONGLONG last = seen_.load(std::memory_order_acquire);
    if (!last || GetTickCount64() - last > staleMs) return {-1, 0};
    uint64_t packed = snap_.load(std::memory_order_acquire);
    return {int(uint32_t(packed)) - 1, uint32_t(packed >> 32)};
}

ImVec2 EnemyTotem::measure(float k, bool totem) const {
    float text = 15.f * k;
    ImVec2 t = theme::bold()->CalcTextSizeA(text, FLT_MAX, 0.f, i18n::tr(label(totem)));
    float icon = iconSide(k), space = icon > 0.f ? 7.f * k : 0.f;
    return {std::round(11.f * k * 2.f + icon + space + t.x), std::round(std::max(icon, t.y) + 5.f * k * 2.f)};
}

void EnemyTotem::paint(ImDrawList* draw, ImVec2 p, float k, bool totem, float alpha, float flash) const {
    ImVec2 size = measure(k, totem), q{p.x + size.x, p.y + size.y};
    float a = ease(alpha), r = std::floor(size.y * 0.5f);
    draw->AddRectFilled(p, q, theme::panel(0.86f * a), r);
    draw->AddRect(p, q, totem ? theme::accent(0.55f * a) : theme::muted(0.24f * a), r, 0, 1.f);
    if (flash > 0.f) draw->AddRect({p.x - 2.f * k, p.y - 2.f * k}, {q.x + 2.f * k, q.y + 2.f * k}, theme::accent(0.6f * flash * a), r + 2.f * k, 0, 1.5f * k);
    float icon = iconSide(k), space = icon > 0.f ? 7.f * k : 0.f;
    ImVec2 at{std::round(p.x + 11.f * k), std::round(p.y + (size.y - icon) * 0.5f)};
    totemIcon(draw, at, icon, theme::muted(0.9f * a), totem ? a : 0.35f * a, !totem, k);
    const char* text = i18n::tr(label(totem));
    float textSize = 15.f * k;
    ImVec2 t = theme::bold()->CalcTextSizeA(textSize, FLT_MAX, 0.f, text);
    draw->AddText(theme::bold(), textSize, {std::round(at.x + icon + space), std::round(p.y + (size.y - t.y) * 0.5f)}, totem ? theme::text(a) : theme::muted(a), text);
}

void EnemyTotem::onFrame(ImDrawList* draw) {
    Snap now = current();
    int state = now.state;
    uint32_t target = now.target;
    float dt = ImGui::GetIO().DeltaTime;
    fade_ = approach(fade_, state >= 0 ? 1.f : 0.f, dt / 0.12f);
    // the same player losing the totem is the moment that matters, so the pill flashes once
    if (state == 0 && shown_ == 1 && target == shownTarget_) flash_ = 1.f;
    if (state >= 0) {
        shown_ = state;
        shownTarget_ = target;
    }
    flash_ = approach(flash_, 0.f, dt / 0.6f);
    if (fade_ <= 0.f || shown_ < 0) {
        if (state < 0) {
            shown_ = -1;
            shownTarget_ = 0;
        }
        return;
    }
    float k = scale();
    ImVec2 size = measure(k, shown_ == 1);
    int from = draw->VtxBuffer.Size;
    paint(draw, place_.at(size, spot(size)), k, shown_ == 1, fade_, flash_);
    hud::dim(draw, from, place_.opacity);
}

void EnemyTotem::drawSettings() {
    // the menu covers the crosshair, so the pill shows here, losing its totem every other second
    float k = scale();
    bool demo = int(ImGui::GetTime() / 1.6) % 2 == 0;
    float flash = demo ? 0.f : std::max(0.f, 1.f - float(std::fmod(ImGui::GetTime(), 1.6)) / 0.6f);
    ImVec2 box = measure(k, demo);
    ImVec2 at = ImGui::GetCursorScreenPos();
    float width = ImGui::GetContentRegionAvail().x;
    ImDrawList* d = ImGui::GetWindowDrawList();
    int from = d->VtxBuffer.Size;
    paint(d, {std::floor(at.x + (width - box.x) * 0.5f), std::floor(at.y + 6.f * k)}, k, demo, 1.f, flash);
    hud::dim(d, from, place_.opacity);
    ImGui::Dummy({width, box.y + 12.f * k});
    ImGui::Spacing();
    bool nearest = nearest_;
    if (theme::toggleRow("Also the nearest player", nearest)) {
        nearest_ = !nearest;
        settings()["nearest"] = !nearest;
        saved();
    }
    theme::hint("The player under your crosshair always counts first. With this on, the nearest player shows when you look away.");
    int range = range_;
    if (nearest_ && theme::slider("Range", &range, 3, 16, i18n::tr("%d blocks"))) {
        range_ = range;
        settings()["range"] = range;
        saved();
    }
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
    ImGui::Spacing();
    int state = current().state;
    theme::stat("Enemy offhand", state < 0 ? i18n::tr("nobody near") : i18n::tr(label(state == 1)), state == 1 ? theme::accent(1.f) : 0);
}

OffhandWarning::OffhandWarning()
    : Module("Offhand Warning",
             "Warns in the middle of the screen as soon as your totem is gone from the offhand, until the next one is "
             "in. So you never fight a round without one. Facet only reads your own offhand and sends nothing.") {
    present("Totem Warning", "Totem", "warning", "Warns the moment your offhand is empty.");
    always_ = setting("always", false);
    size_ = std::clamp(setting("size", 100), 60, 200);
    light_ = setting("slot", true);
    auto& s = settings();
    slot_ = {config::read(s, "slotX", 0.f), config::read(s, "slotY", 0.f), config::read(s, "slotW", 0.f), config::read(s, "slotH", 0.f)};
    if (!(slot_.w > 4.f && slot_.w < 64.f && slot_.h > 4.f && slot_.h < 64.f && std::fabs(slot_.x) < 400.f && slot_.y < 0.f && slot_.y > -200.f))
        slot_ = {};
    place_.load(settings());
    world::onTick([this](uintptr_t player) { tick(player); });
    hud::add({"Totem Warning", &place_, [this] { return available(); }, [this] { return enabled(); }, [this] { return scale(); }, [this](float k) { return measure(k); },
              [this](ImVec2 size) { return spot(size); },
              [this](ImDrawList* d, ImVec2 at, float k, float alpha) { paint(d, at, k, alpha, 0.5f); },
              [this] {
                  place_.store(settings());
                  saved();
              }});
}

float OffhandWarning::scale() const { return ui::scale() * float(size_.load()) / 100.f; }

ImVec2 OffhandWarning::spot(ImVec2 size) const {
    auto& io = ImGui::GetIO();
    return {std::floor(io.DisplaySize.x * 0.5f - size.x * 0.5f), std::floor(io.DisplaySize.y * 0.68f - size.y * 0.5f)};
}

ImVec2 OffhandWarning::measure(float k) const {
    float textSize = 16.f * k, icon = iconSide(k), space = icon > 0.f ? 8.f * k : 0.f;
    ImVec2 t = theme::bold()->CalcTextSizeA(textSize, FLT_MAX, 0.f, i18n::tr("Offhand empty"));
    return {std::round(12.f * k * 2.f + icon + space + t.x), std::round(std::max(icon, t.y) + 6.f * k * 2.f)};
}

bool OffhandWarning::available() const { return world::hooked() && equip::usable(); }

bool OffhandWarning::active() const {
    ULONGLONG last = seen_.load(std::memory_order_acquire);
    return warn_.load(std::memory_order_acquire) && last && GetTickCount64() - last <= staleMs;
}

bool OffhandWarning::draws() const { return fade_ > 0.f || active() || (totemIn_.load(std::memory_order_relaxed) && !slot_.known()); }

void OffhandWarning::onDisable() {
    warn_.store(false, std::memory_order_release);
    totemIn_.store(false, std::memory_order_release);
    seen_.store(0, std::memory_order_release);
    hadTotem_ = false;
    fade_ = 0.f;
}

void OffhandWarning::tick(uintptr_t player) {
    if (!enabled()) return;
    game::Ref self = equip::refOf(player);
    equip::Hand h = equip::ready(self) ? equip::offhand(self) : equip::Hand::Unknown;
    ULONGLONG now = GetTickCount64();
    if (h == equip::Hand::Unknown) {
        warn_.store(false, std::memory_order_release);
        totemIn_.store(false, std::memory_order_release);
        seen_.store(now, std::memory_order_release);
        return;
    }
    totemIn_.store(h == equip::Hand::Totem, std::memory_order_release);
    if (h == equip::Hand::Totem) {
        hadTotem_ = true;
        warn_.store(false, std::memory_order_release);
        seen_.store(now, std::memory_order_release);
        return;
    }
    if (hadTotem_) {
        hadTotem_ = false;
        since_ = now;
    }
    bool recent = since_.load() && now - since_.load() < warnMs;
    warn_.store(always_ || recent, std::memory_order_release);
    seen_.store(now, std::memory_order_release);
}

void OffhandWarning::paint(ImDrawList* draw, ImVec2 p, float k, float alpha, float pulse) const {
    const char* text = i18n::tr("Offhand empty");
    float textSize = 16.f * k, icon = iconSide(k), space = icon > 0.f ? 8.f * k : 0.f;
    ImVec2 t = theme::bold()->CalcTextSizeA(textSize, FLT_MAX, 0.f, text);
    ImVec2 size = measure(k), q{p.x + size.x, p.y + size.y};
    float a = ease(alpha), r = std::floor(size.y * 0.5f);
    draw->AddRectFilled(p, q, theme::panel(0.9f * a), r);
    draw->AddRect(p, q, theme::bad((0.45f + 0.4f * pulse) * a), r, 0, 1.5f * k);
    ImVec2 at{std::round(p.x + 12.f * k), std::round(p.y + (size.y - icon) * 0.5f)};
    totemIcon(draw, at, icon, theme::bad(a), 0.4f * a, true, k);
    draw->AddText(theme::bold(), textSize, {std::round(at.x + icon + space), std::round(p.y + (size.y - t.y) * 0.5f)}, theme::text(a), text);
}

// The HUD's offhand slot is the totem the game draws at the bottom, outside the 182 GUI units of the hotbar. It is
// kept in GUI units from the bottom centre, so it follows the window size and the GUI scale.
void OffhandWarning::learnSlot() {
    float s = slots::guiScale();
    if (!totemIn_ || s <= 0.f) return;
    ULONGLONG now = GetTickCount64();
    if (slot_.known() && now - learnedAt_ < 2000) return;
    learnedAt_ = now;
    auto& io = ImGui::GetIO();
    float mid = io.DisplaySize.x * 0.5f, bottom = io.DisplaySize.y;
    for (auto& t : slots::recentTotems()) {
        float cx = t.x + t.w * 0.5f, cy = t.y + t.h * 0.5f;
        if (std::fabs(cx - mid) < 91.f * s + t.w * 0.5f || bottom - cy > 48.f * s) continue;
        Slot found{(t.x - mid) / s, (t.y - bottom) / s, t.w / s, t.h / s};
        if (!(found.w > 4.f && found.w < 64.f && found.h > 4.f && found.h < 64.f && std::fabs(found.x) < 400.f && found.y < 0.f && found.y > -200.f))
            continue;
        if (std::fabs(found.x - slot_.x) < 0.5f && std::fabs(found.y - slot_.y) < 0.5f && std::fabs(found.w - slot_.w) < 0.5f) return;
        if (!slot_.known()) logger::info("offhand warning: offhand slot found");
        slot_ = found;
        auto& set = settings();
        set["slotX"] = slot_.x;
        set["slotY"] = slot_.y;
        set["slotW"] = slot_.w;
        set["slotH"] = slot_.h;
        saved();
        return;
    }
}

void OffhandWarning::paintSlot(ImDrawList* draw, float alpha, float pulse) const {
    float s = slots::guiScale();
    if (s <= 0.f || !slot_.known()) return;
    auto& io = ImGui::GetIO();
    ImVec2 a{std::floor(io.DisplaySize.x * 0.5f + (slot_.x - 2.f) * s), std::floor(io.DisplaySize.y + (slot_.y - 2.f) * s)};
    ImVec2 b{std::floor(a.x + (slot_.w + 4.f) * s), std::floor(a.y + (slot_.h + 4.f) * s)};
    float round = 3.f * s;
    for (int i = 0; i < 6; i++) {
        float grow = (float(i) + 0.5f) * 1.4f * s, fall = 1.f - float(i) / 6.f;
        draw->AddRect({a.x - grow, a.y - grow}, {b.x + grow, b.y + grow}, theme::bad(alpha * (0.2f + 0.2f * pulse) * fall * fall), round + grow, 0, 1.6f * s);
    }
    draw->AddRectFilled(a, b, theme::bad(alpha * (0.08f + 0.08f * pulse)), round);
    draw->AddRect(a, b, theme::bad(alpha * (0.6f + 0.4f * pulse)), round, 0, 1.5f * s);
}

void OffhandWarning::onFrame(ImDrawList* draw) {
    learnSlot();
    float dt = ImGui::GetIO().DeltaTime;
    fade_ = approach(fade_, active() ? 1.f : 0.f, dt / 0.15f);
    if (fade_ <= 0.f) return;
    float k = scale();
    float pulse = 0.5f + 0.5f * std::sin(float(ImGui::GetTime()) * 6.f);
    ImVec2 size = measure(k);
    int from = draw->VtxBuffer.Size;
    paint(draw, place_.at(size, spot(size)), k, fade_, pulse);
    if (light_ && input::gameMouse()) paintSlot(draw, fade_, pulse);
    hud::dim(draw, from, place_.opacity);
}

void OffhandWarning::drawSettings() {
    bool always = always_;
    if (theme::toggleRow("Always when no totem", always)) {
        always_ = !always;
        settings()["always"] = !always;
        saved();
    }
    theme::hint("Off: it only warns for 20 seconds after a totem was used or moved, so it stays quiet outside of fights.");
    bool light = light_;
    if (theme::toggleRow("Light up the offhand slot", light)) {
        light_ = !light;
        settings()["slot"] = !light;
        saved();
    }
    theme::hint(slot_.known() ? "The offhand slot next to your hotbar glows red while the warning is up."
                              : "The offhand slot next to your hotbar glows red while the warning is up. Facet learns where it is "
                                "the first time a totem sits in your offhand.");
    int size = size_;
    if (theme::slider("Size", &size, 60, 200, "%d %%")) {
        size_ = size;
        settings()["size"] = size;
        saved();
    }
    if (hud::settings(place_)) {
        place_.store(settings());
        saved();
    }
    ImGui::Spacing();
    float k = scale();
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 at = ImGui::GetCursorScreenPos();
    ImVec2 box = measure(k);
    float h = box.y + 12.f * k;
    ImDrawList* d = ImGui::GetWindowDrawList();
    int from = d->VtxBuffer.Size;
    paint(d, {std::floor(at.x + (width - box.x) * 0.5f), std::floor(at.y + (h - box.y) * 0.5f)}, k, 1.f, 0.5f + 0.5f * std::sin(float(ImGui::GetTime()) * 6.f));
    hud::dim(d, from, place_.opacity);
    ImGui::Dummy({width, h});
}

static const i18n::Entry german[] = {
    {"Shows if your opponent still holds a totem.", "Zeigt, ob dein Gegner noch ein Totem hält."},
    {"Warns the moment your offhand is empty.", "Warnt, sobald deine Offhand leer ist."},
    {"Shows above the crosshair if the player you fight has a totem in their offhand. When it's gone, the next "
     "pop kills. Facet only reads what your game already shows you and sends nothing.",
     "Zeigt über dem Fadenkreuz, ob der Spieler, gegen den du kämpfst, ein Totem in der Offhand hat. Ist es weg, ist der "
     "nächste Treffer tödlich. Facet liest nur, was dein Spiel dir ohnehin zeigt, und sendet nichts."},
    {"Totem", "Totem"},
    {"No totem", "Kein Totem"},
    {"Also the nearest player", "Auch den nächsten Spieler"},
    {"The player under your crosshair always counts first. With this on, the nearest player shows when you look away.",
     "Der Spieler unter deinem Fadenkreuz zählt immer zuerst. Ist das an, wird der nächste Spieler gezeigt, wenn du wegschaust."},
    {"Range", "Reichweite"},
    {"%d blocks", "%d Blöcke"},
    {"Size", "Größe"},
    {"Distance to crosshair", "Abstand zum Fadenkreuz"},
    {"Enemy offhand", "Offhand des Gegners"},
    {"nobody near", "niemand in der Nähe"},
    {"Warns in the middle of the screen as soon as your totem is gone from the offhand, until the next one is "
     "in. So you never fight a round without one. Facet only reads your own offhand and sends nothing.",
     "Warnt in der Bildschirmmitte, sobald dein Totem aus der Offhand weg ist, bis das nächste drin ist. So kämpfst du nie "
     "eine Runde ohne. Facet liest nur deine eigene Offhand und sendet nichts."},
    {"Offhand empty", "Offhand leer"},
    {"Light up the offhand slot", "Offhand-Slot leuchten lassen"},
    {"The offhand slot next to your hotbar glows red while the warning is up.",
     "Der Offhand-Slot neben deiner Hotbar leuchtet rot, solange die Warnung da ist."},
    {"The offhand slot next to your hotbar glows red while the warning is up. Facet learns where it is "
     "the first time a totem sits in your offhand.",
     "Der Offhand-Slot neben deiner Hotbar leuchtet rot, solange die Warnung da ist. Wo er sitzt, merkt sich Facet, "
     "sobald zum ersten Mal ein Totem in deiner Offhand steckt."},
    {"Always when no totem", "Immer, wenn kein Totem drin ist"},
    {"Off: it only warns for 20 seconds after a totem was used or moved, so it stays quiet outside of fights.",
     "Aus: Die Warnung kommt nur 20 Sekunden lang, nachdem ein Totem verbraucht oder verschoben wurde. Außerhalb von Kämpfen bleibt sie still."},
};
static const i18n::Table table(german);
