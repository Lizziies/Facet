#include "TotemLock.hpp"
#include "ItemGlow.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Equipment.hpp"
#include "game/World.hpp"
#include "hook/Dx.hpp"
#include "hook/Input.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace {

std::atomic<TotemLock*> self{nullptr};

enum Kind { Empty, Totem, Refill, Swap, Other };

struct Seen {
    totemlock::Rect r;
    ULONGLONG at;
    uintptr_t item;
    Kind kind;
};

// A screen draws each slot every frame, so a slot not drawn for this long is gone (screen closed, item moved).
constexpr ULONGLONG freshMs = 120;
constexpr ULONGLONG flashMs = 650;

std::mutex lock;
std::vector<Seen> slots;
totemlock::Rect flashRect{};
bool flashTotem = false;
std::atomic<ULONGLONG> flashAt{0};
// equip::Hand of the local player's offhand, written every player tick
std::atomic<int> offhand{int(equip::Hand::Unknown)};
bool loggedFirst = false;
bool loggedHand = false;

Kind kindOf(uintptr_t item, int glow) {
    if (!item) return Empty;
    switch (glow) {
    case ItemGlow::Totem: return Totem;
    case ItemGlow::Crystal:
    case ItemGlow::Anchor:
    case ItemGlow::Glowstone:
    case ItemGlow::Obsidian: return Refill;
    default: break;
    }
    std::string id = equip::itemId(item);
    if (id == "minecraft:air") return Empty;
    if (id == "minecraft:ender_pearl") return Refill;
    if (id == "minecraft:crossbow" || id == "minecraft:experience_bottle") return Swap;
    return Other;
}

// The hotbar is the lowest full row of slots. If the game also draws the HUD's hotbar under the screen, the screen's
// own hotbar row holds the same items in the same order.
bool inHotbar(const std::vector<const Seen*>& fresh, const Seen& hit) {
    auto row = [&](float y, float h) {
        std::vector<const Seen*> r;
        for (auto* s : fresh)
            if (std::fabs(s->r.y - y) < 0.5f && std::fabs(s->r.h - h) < 0.5f) r.push_back(s);
        std::sort(r.begin(), r.end(), [](const Seen* a, const Seen* b) { return a->r.x < b->r.x; });
        return r;
    };
    const Seen* lowest = nullptr;
    for (auto* s : fresh)
        if ((!lowest || s->r.y > lowest->r.y + 0.5f) && row(s->r.y, s->r.h).size() >= 9) lowest = s;
    if (!lowest) return false;
    auto bottom = row(lowest->r.y, lowest->r.h);
    auto mine = row(hit.r.y, hit.r.h);
    if (std::fabs(hit.r.y - lowest->r.y) < 0.5f) return true;
    if (mine.size() != bottom.size()) return false;
    for (size_t i = 0; i < mine.size(); i++)
        if (mine[i]->item != bottom[i]->item) return false;
    return true;
}

bool shiftDown() {
    input::Ours ours;
    return (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
}

bool cursor(float& x, float& y) {
    HWND w = dx::window();
    POINT p{};
    {
        input::Ours ours;
        if (!w || !GetCursorPos(&p)) return false;
    }
    if (!ScreenToClient(w, &p)) return false;
    x = float(p.x);
    y = float(p.y);
    return true;
}

void flash(const Seen& s, ULONGLONG now) {
    flashRect = s.r;
    flashTotem = s.kind == Totem;
    flashAt = now;
}

// Runs on whichever thread reads the mouse when a press starts. It reads only Facet's own copy of the slots.
// Left clicks beside the slots (buttons, tabs, closing the screen) and on empty slots always go through.
bool test(int button) {
    TotemLock* m = self.load();
    if (!m || !m->enabled()) return false;
    float x, y;
    if (!cursor(x, y)) return false;
    bool shift = shiftDown();
    ULONGLONG now = GetTickCount64();
    std::scoped_lock g(lock);
    bool anyTotem = false;
    const Seen* hit = nullptr;
    std::vector<const Seen*> fresh;
    for (auto& s : slots) {
        if (now - s.at > freshMs) continue;
        fresh.push_back(&s);
        anyTotem |= s.kind == Totem;
        if (x >= s.r.x && y >= s.r.y && x < s.r.x + s.r.w && y < s.r.y + s.r.h) hit = &s;
    }
    if (!anyTotem) return false;
    // A right press splits a stack, and dragged out of the slots that half stays on the cursor with nowhere to go,
    // so with totems around the right button does nothing anywhere in the screen.
    if (button == 1) {
        if (hit) flash(*hit, now);
        return true;
    }
    if (!hit || hit->kind == Empty) return false;
    bool pass = false;
    if (shift) {
        // an unreadable offhand counts as filled, so a broken read never locks the whole inventory
        bool filled = offhand.load(std::memory_order_relaxed) != int(equip::Hand::Empty) &&
                      offhand.load(std::memory_order_relaxed) != int(equip::Hand::Other);
        pass = hit->kind == Totem || (filled && (hit->kind == Swap || (hit->kind == Refill && !inHotbar(fresh, *hit))));
    }
    if (pass) return false;
    flash(*hit, now);
    if (!loggedFirst) {
        loggedFirst = true;
        logger::info("totem lock: first click on a slot held back");
    }
    return true;
}

}

namespace totemlock {

bool listening() {
    TotemLock* m = self.load(std::memory_order_relaxed);
    return m && m->enabled() && !input::gameMouse();
}

void seen(const Rect& r, uintptr_t item, int glowKind) {
    Kind kind = kindOf(item, glowKind);
    ULONGLONG now = GetTickCount64();
    std::scoped_lock g(lock);
    std::erase_if(slots, [&](const Seen& s) { return now - s.at > freshMs; });
    for (auto& s : slots)
        if (std::fabs(s.r.x - r.x) < 0.5f && std::fabs(s.r.y - r.y) < 0.5f) {
            s = {r, now, item, kind};
            return;
        }
    if (slots.size() < 192) slots.push_back({r, now, item, kind});
}

}

TotemLock::TotemLock()
    : Module("Totem Lock",
             "While a screen shows totems, your inventory locks and only Shift+click moves anything. With an empty offhand "
             "that is only a totem, which the game puts into the offhand. Once a totem is there, Shift+click also moves "
             "totems, crossbows and XP bottles between inventory and hotbar, and refills crystals, anchors, glowstone, "
             "obsidian and ender pearls from the inventory into the hotbar, where they keep their place. Plain clicks, dragging and right "
             "click (splitting a stack) do nothing, so a misclick can never grab the wrong item while you re-totem. Without "
             "totems everything clicks as usual. Facet sends nothing itself: the click is simply not passed to the game, so "
             "it costs no FPS and adds no input delay.") {
    present("Clutch Lock", "Totem", "lock", "With totems around, only Shift+click moves items, the offhand totem first.");
    flash_ = setting("flash", true);
    if (!ItemGlow::slotsReadable()) logger::warn("totem lock: item slots can't be read on this version, module stays grey");
    world::onTick([this](uintptr_t player) { tick(player); });
    self = this;
}

void TotemLock::tick(uintptr_t player) {
    if (!enabled()) return;
    game::Ref me = equip::refOf(player);
    auto hand = equip::ready(me) ? equip::offhand(me) : equip::Hand::Unknown;
    offhand.store(int(hand), std::memory_order_relaxed);
    if (hand == equip::Hand::Unknown || std::exchange(loggedHand, true)) return;
    logger::info("totem lock: offhand read, {}", hand == equip::Hand::Totem ? "totem" : hand == equip::Hand::Empty ? "empty" : "other item");
}

TotemLock::~TotemLock() {
    input::guardClicks(nullptr);
    self = nullptr;
}

bool TotemLock::available() const { return ItemGlow::slotsReadable(); }

void TotemLock::onEnable() { input::guardClicks(test); }

void TotemLock::onDisable() {
    input::guardClicks(nullptr);
    flashAt = 0;
    std::scoped_lock g(lock);
    slots.clear();
}

bool TotemLock::draws() const { return flash_ && GetTickCount64() - flashAt.load() < flashMs; }

void TotemLock::onFrame(ImDrawList* draw) {
    if (!draws()) return;
    totemlock::Rect r;
    bool totem;
    {
        std::scoped_lock g(lock);
        r = flashRect;
        totem = flashTotem;
    }
    float t = float(GetTickCount64() - flashAt.load()) / float(flashMs);
    float alpha = 1.f - t * t;
    float px = std::max(1.f, r.px);
    ImVec2 a{r.x - px, r.y - px}, b{r.x + r.w + px, r.y + r.h + px};
    draw->AddRect(a, b, totem ? theme::accent(alpha) : theme::muted(alpha), 3.f * px, 0, 1.6f * px);
    const char* label = totem ? i18n::tr("Shift") : i18n::tr("Locked");
    float size = std::max(11.f, 6.f * px);
    ImVec2 ts = theme::bold()->CalcTextSizeA(size, FLT_MAX, 0.f, label);
    float padX = 2.f * px, padY = 1.f * px;
    ImVec2 c{(a.x + b.x) * 0.5f, a.y - 2.f * px - ts.y * 0.5f - padY};
    ImVec2 la{c.x - ts.x * 0.5f - padX, c.y - ts.y * 0.5f - padY}, lb{c.x + ts.x * 0.5f + padX, c.y + ts.y * 0.5f + padY};
    draw->AddRectFilled(la, lb, theme::panel(0.9f * alpha), 2.f * px);
    draw->AddText(theme::bold(), size, {la.x + padX, la.y + padY}, theme::text(alpha), label);
}

void TotemLock::save() {
    auto& s = settings();
    s["flash"] = flash_.load();
    saved();
}

void TotemLock::drawSettings() {
    auto flag = [&](const char* label, std::atomic<bool>& value) {
        if (!theme::toggleRow(label, value)) return;
        value = !value;
        save();
    };
    flag("Show a hint on the slot", flash_);
    theme::stat("Clicks held back", std::to_string(input::swallowedClicks()));
    static constexpr const char* hands[] = {"Not read yet", "Empty", "Totem", "Other item"};
    theme::stat("Offhand", i18n::tr(hands[std::clamp(offhand.load(), 0, 3)]));
    theme::hint("Counts every slot the game draws, the hotbar and chests included. To sort your inventory, turn the module off for a moment.");
}

static const i18n::Entry german[] = {
    {"With totems around, only Shift+click moves items, the offhand totem first.", "Mit Totems im Inventar bewegt nur Shift+Klick etwas, zuerst das Offhand-Totem."},
    {"While a screen shows totems, your inventory locks and only Shift+click moves anything. With an empty offhand "
     "that is only a totem, which the game puts into the offhand. Once a totem is there, Shift+click also moves "
     "totems, crossbows and XP bottles between inventory and hotbar, and refills crystals, anchors, glowstone, "
     "obsidian and ender pearls from the inventory into the hotbar, where they keep their place. Plain clicks, dragging and right "
     "click (splitting a stack) do nothing, so a misclick can never grab the wrong item while you re-totem. Without "
     "totems everything clicks as usual. Facet sends nothing itself: the click is simply not passed to the game, so "
     "it costs no FPS and adds no input delay.",
     "Solange ein Fenster Totems zeigt, ist dein Inventar gesperrt und nur Shift+Klick bewegt etwas. Mit leerer "
     "Offhand ist das nur ein Totem, das das Spiel in die Offhand legt. Sobald dort ein Totem ist, verschiebt "
     "Shift+Klick auch Totems, Armbrüste und XP-Flaschen zwischen Inventar und Hotbar und füllt Crystals, Anker, "
     "Glowstone, Obsidian und Enderperlen aus dem Inventar in die Hotbar nach, wo sie ihren festen Platz behalten. Normale "
     "Klicks, Ziehen und Rechtsklick (Stack teilen) machen nichts, so greifst du beim Nachlegen nie aus Versehen "
     "das falsche Item. Ohne Totems klickt alles wie gewohnt. Facet schickt selbst nichts: Der Klick wird nur nicht "
     "an das Spiel weitergegeben, das kostet keine FPS und keinen Input-Lag."},
    {"Show a hint on the slot", "Hinweis am Slot zeigen"},
    {"Clicks held back", "Abgefangene Klicks"},
    {"Locked", "Gesperrt"},
    {"Offhand", "Offhand"},
    {"Not read yet", "Noch nicht gelesen"},
    {"Empty", "Leer"},
    {"Other item", "Anderes Item"},
    {"Counts every slot the game draws, the hotbar and chests included. To sort your inventory, turn the module off for a moment.",
     "Gilt für jeden Slot, den das Spiel zeichnet, auch Hotbar und Kisten. Zum Sortieren schalte das Modul kurz aus."},
};
static const i18n::Table table(german);
