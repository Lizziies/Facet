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
std::atomic<bool> gClutchOn{true};
std::atomic<bool> gHotbarOn{true};
std::atomic<int> pickedDropKey{-1};
bool listeningDropKey = false;

void onPickedDropKey(int vk) { pickedDropKey.store(vk, std::memory_order_release); }

enum Kind { Empty, Totem, Refill, Swap, Other };

struct Seen {
    totemlock::Rect r;
    ULONGLONG at;
    uintptr_t item;
    Kind kind;
};

constexpr ULONGLONG freshMs = 150;
constexpr ULONGLONG flashMs = 650;

std::mutex lock;
std::vector<Seen> slots;
std::atomic<ULONGLONG> lastSlotAt{0};
totemlock::Rect flashRect{};
bool flashTotem = false;
std::atomic<ULONGLONG> flashAt{0};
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

// Runs on whichever thread reads the mouse when a press starts in an open screen.
bool test(int button) {
    TotemLock* m = self.load();
    if (!m || !m->enabled() || !gClutchOn.load(std::memory_order_relaxed)) return false;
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
    if (button == 1) {
        if (hit) flash(*hit, now);
        return true;
    }
    if (!hit || hit->kind == Empty) return false;
    bool pass = false;
    if (shift) {
        bool filled = offhand.load(std::memory_order_relaxed) != int(equip::Hand::Empty) &&
                      offhand.load(std::memory_order_relaxed) != int(equip::Hand::Other);
        pass = hit->kind == Totem || (filled && (hit->kind == Swap || (hit->kind == Refill && !inHotbar(fresh, *hit))));
    }
    if (pass) return false;
    flash(*hit, now);
    if (!loggedFirst) {
        loggedFirst = true;
        logger::info("inventory lock: first misclick on a slot held back");
    }
    return true;
}

}

namespace totemlock {

bool listening() {
    TotemLock* m = self.load(std::memory_order_relaxed);
    if (!m || !m->enabled() || input::gameMouse()) {
        input::setContainerOpenHint(false);
        return false;
    }
    // Keep container hint fresh based on recent slot draws so chat/sign typing is never mistaken for an inventory screen.
    ULONGLONG age = GetTickCount64() - lastSlotAt.load(std::memory_order_relaxed);
    input::setContainerOpenHint(age <= 220);
    return gClutchOn.load(std::memory_order_relaxed) || gHotbarOn.load(std::memory_order_relaxed);
}

void seen(const Rect& r, uintptr_t item, int glowKind) {
    Kind kind = kindOf(item, glowKind);
    ULONGLONG now = GetTickCount64();
    lastSlotAt.store(now, std::memory_order_relaxed);
    input::setContainerOpenHint(true);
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
             "Three independent inventory safeguards in one module: Drop Lock blocks accidental Q presses, "
             "Container Hotbar Lock blocks number keys 1–9 in open inventories and chests (replacing the InventoryL "
             "resource pack while keeping Shift+click intact), and Clutch Lock keeps plain misclicks off your slots "
             "whenever totems are visible. Purely client-side input filtering — nothing extra is sent.") {
    present("Inventory Lock", "Totem", "lock", "Drop Lock (Q), Container Hotbar Lock (1–9) and Clutch Lock.");
    world::onTick([this](uintptr_t player) { tick(player); }, "Inventory Lock tick");
    self = this;
}

void TotemLock::syncInput() {
    const bool on = enabled();
    const bool slotsOk = ItemGlow::slotsReadable();
    gClutchOn.store(on && clutchLock_.load() && slotsOk, std::memory_order_release);
    gHotbarOn.store(on && hotbarLock_.load() && slotsOk, std::memory_order_release);
    input::setDropLock(on && dropLock_.load(), dropKey_.load());
    input::setHotbarLock(on && hotbarLock_.load() && slotsOk);
    input::guardClicks(on && clutchLock_.load() && slotsOk ? test : nullptr);
    if (!on) input::setContainerOpenHint(false);
}

void TotemLock::readSettings() {
    dropLock_ = setting("dropLock", false);
    dropKey_ = std::clamp(setting("dropKey", int('Q')), 8, 254);
    hotbarLock_ = setting("hotbarLock", false);
    clutchLock_ = setting("clutchLock", true);
    flash_ = setting("flash", true);
    syncInput();
}

void TotemLock::tick(uintptr_t player) {
    if (!enabled()) return;
    // Clear stale container hint if no item slots were drawn recently
    if (input::gameMouse() || GetTickCount64() - lastSlotAt.load(std::memory_order_relaxed) > 220)
        input::setContainerOpenHint(false);
    if (!clutchLock_.load(std::memory_order_relaxed)) return;
    game::Ref me = equip::refOf(player);
    auto hand = equip::ready(me) ? equip::offhand(me) : equip::Hand::Unknown;
    offhand.store(int(hand), std::memory_order_relaxed);
    if (hand == equip::Hand::Unknown || std::exchange(loggedHand, true)) return;
    logger::info("inventory lock: offhand read, {}", hand == equip::Hand::Totem ? "totem" : hand == equip::Hand::Empty ? "empty" : "other item");
}

TotemLock::~TotemLock() {
    input::guardClicks(nullptr);
    input::setDropLock(false, 'Q');
    input::setHotbarLock(false);
    input::setContainerOpenHint(false);
    if (listeningDropKey) {
        input::stopCapture(onPickedDropKey);
        listeningDropKey = false;
    }
    self = nullptr;
}

bool TotemLock::available() const { return true; }

void TotemLock::onEnable() { syncInput(); }

void TotemLock::onDisable() {
    syncInput();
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
    s["dropLock"] = dropLock_.load();
    s["dropKey"] = dropKey_.load();
    s["hotbarLock"] = hotbarLock_.load();
    s["clutchLock"] = clutchLock_.load();
    s["flash"] = flash_.load();
    saved();
    syncInput();
}

void TotemLock::drawSettings() {
    if (listeningDropKey) {
        int vk = pickedDropKey.exchange(-1, std::memory_order_acq_rel);
        if (vk >= 0) {
            listeningDropKey = false;
            if (vk > 0) {
                dropKey_ = vk;
                save();
            }
        } else if (!input::capturingKey()) {
            listeningDropKey = false;
        }
    }

    const bool slotsOk = ItemGlow::slotsReadable();
    theme::heading("Locks");
    auto flag = [&](const char* label, std::atomic<bool>& value, bool usable = true) {
        if (!theme::toggleRow(label, value, usable)) return;
        value = !value;
        save();
    };
    flag("Drop Lock (block Q / drop key)", dropLock_);
    if (dropLock_) {
        std::string shown = listeningDropKey ? i18n::tr("Press a key …") : theme::keyName(dropKey_.load());
        if (theme::buttonRow("Drop key to block", shown.c_str()) && !listeningDropKey) {
            pickedDropKey.store(-1, std::memory_order_relaxed);
            listeningDropKey = true;
            input::captureKey(onPickedDropKey);
        }
    }
    flag("Container Hotbar Lock (block 1–9 in inventories)", hotbarLock_, slotsOk);
    theme::hint("Blocks hotbar keys 1–9 while an inventory, chest, furnace or trade screen is open — replaces the InventoryL resource pack while Shift+click stays normal.");
    flag("Clutch Lock (Shift+click only around totems)", clutchLock_, slotsOk);
    if (clutchLock_ && slotsOk) flag("Show a hint on the slot", flash_);

    theme::stat("Clicks held back", std::to_string(input::swallowedClicks()));
    static constexpr const char* hands[] = {"Not read yet", "Empty", "Totem", "Other item"};
    theme::stat("Offhand", i18n::tr(hands[std::clamp(offhand.load(), 0, 3)]));
    theme::hint("Chat and sign typing are never blocked. Turn off a lock temporarily whenever you want to drop or sort items.");
}

static const i18n::Entry german[] = {
    {"Drop Lock (Q), Container Hotbar Lock (1–9) and Clutch Lock.", "Drop-Sperre (Q), Hotbar-Sperre in Containern (1–9) und Clutch Lock."},
    {"Three independent inventory safeguards in one module: Drop Lock blocks accidental Q presses, "
     "Container Hotbar Lock blocks number keys 1–9 in open inventories and chests (replacing the InventoryL "
     "resource pack while keeping Shift+click intact), and Clutch Lock keeps plain misclicks off your slots "
     "whenever totems are visible. Purely client-side input filtering — nothing extra is sent.",
     "Drei getrennte Inventar-Sperren in einem Modul: Drop Lock blockiert versehentliches Q-Droppen, "
     "Container Hotbar Lock sperrt die Tasten 1–9 in offenen Inventaren und Kisten (ersetzt dein InventoryL-Pack, "
     "Shift+Klick bleibt ganz normal), und Clutch Lock schützt deine Slots bei Totems vor Fehlklicks. Rein clientseitig."},
    {"Locks", "Sperren"},
    {"Drop Lock (block Q / drop key)", "Drop Lock (Q / Drop-Taste sperren)"},
    {"Drop key to block", "Gesperrte Drop-Taste"},
    {"Container Hotbar Lock (block 1–9 in inventories)", "Hotbar-Sperre in Inventaren (1–9 sperren)"},
    {"Blocks hotbar keys 1–9 while an inventory, chest, furnace or trade screen is open — replaces the InventoryL resource pack while Shift+click stays normal.",
     "Sperrt die Tasten 1–9, solange Inventar, Kiste, Ofen oder Handel offen sind – ersetzt dein InventoryL-Pack, Shift+Klick bleibt normal."},
    {"Clutch Lock (Shift+click only around totems)", "Clutch Lock (bei Totems nur Shift+Klick)"},
    {"Show a hint on the slot", "Hinweis am Slot zeigen"},
    {"Clicks held back", "Abgefangene Klicks"},
    {"Locked", "Gesperrt"},
    {"Offhand", "Offhand"},
    {"Not read yet", "Noch nicht gelesen"},
    {"Empty", "Leer"},
    {"Other item", "Anderes Item"},
    {"Chat and sign typing are never blocked. Turn off a lock temporarily whenever you want to drop or sort items.",
     "Schreiben im Chat oder auf Schildern wird nie blockiert. Zum Sortieren oder Wegwerfen die passende Sperre kurz ausschalten."},
};
static const i18n::Table table(german);
