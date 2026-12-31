#include "TotemLock.hpp"
#include "ItemGlow.hpp"
#include "core/Clock.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Equipment.hpp"
#include "game/Memory.hpp"
#include "game/World.hpp"
#include "hook/Dx.hpp"
#include "hook/Input.hpp"
#include "sig/Sigs.hpp"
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

constexpr const char* dropNames[] = {"Every item", "Only what you fight with"};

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

bool fighting(uintptr_t player) {
    static uintptr_t seen = 0;
    static bool keep = true;
    const uintptr_t stack = world::carriedItem(player), item = stack ? mem::pointer(mem::pointer(stack + sigs::cachedOffset<struct LockStackItem>("stack.item", 8))) : 0;
    if (!item) return false;
    if (item == std::exchange(seen, item)) return keep;
    const std::string id = equip::itemId(item);
    static constexpr const char* names[] = {"totem", "crystal", "anchor", "glowstone", "obsidian", "pearl", "golden_apple", "experience",
                                            "sword", "_axe", "pickaxe", "mace", "trident", "bow", "shield", "helmet",
                                            "chestplate", "leggings", "boots", "elytra", "wind_charge"};
    keep = std::any_of(std::begin(names), std::end(names), [&](const char* n) { return id.find(n) != std::string::npos; });
    return keep;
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
    flashAt = fine::ms();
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
             "Keeps you from dropping items with Q, from moving them with the number keys and from misclicks around your "
             "totems. Every lock on its own.") {
    present("Inventory Lock", "Totem", "lock", "Protects your totems and hotbar.");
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
    dropWhat_ = std::clamp(setting("dropWhat", 0), 0, 1);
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
    if (dropLock_.load(std::memory_order_relaxed)) input::pauseDropLock(dropWhat_ == 1 && !fighting(player));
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

bool TotemLock::draws() const { return flash_ && fine::ms() - flashAt.load() < flashMs; }

void TotemLock::onFrame(ImDrawList* draw) {
    if (!draws()) return;
    totemlock::Rect r;
    bool totem;
    {
        std::scoped_lock g(lock);
        r = flashRect;
        totem = flashTotem;
    }
    float t = float(fine::ms() - flashAt.load()) / float(flashMs);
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

    const bool slotsOk = settable(ItemGlow::slotsReadable());
    bool changed = flag("Lock the drop key", dropLock_, "dropLock", "Chat and signs are never blocked. Turn a lock off for a moment to drop or sort items.");
    if (dropLock_) {
        std::string shown = listeningDropKey ? i18n::tr("Press a key …") : theme::keyName(dropKey_.load());
        if (theme::buttonRow("Drop key", shown.c_str()) && !listeningDropKey) {
            pickedDropKey.store(-1, std::memory_order_relaxed);
            listeningDropKey = true;
            input::captureKey(onPickedDropKey);
        }
        changed |= pick("Protects", "dropWhat", dropNames, dropWhat_);
        if (dropWhat_ == 1) theme::hint("Totems, crystals, anchors, pearls, apples, weapons, tools and armor stay, blocks and the rest can be dropped. In an open inventory the key stays locked.");
    }
    changed |= flag("Lock the number keys in inventories", hotbarLock_, "hotbarLock", "The keys 1 to 9 move nothing while an inventory, a chest or a trade is open. Shift+click works as always.", slotsOk);
    changed |= flag("Only Shift+click around totems", clutchLock_, "clutchLock", "While a totem is in sight, a plain click on a filled slot does nothing. Shift+click still moves totems, and once one is in your offhand also what you refill.", slotsOk);
    if (clutchLock_ && slotsOk) changed |= flag("Show a hint on the slot", flash_, "flash");
    if (changed) syncInput();

    const theme::Aside more("More");
    theme::live("Clicks held back", std::to_string(input::swallowedClicks()));
    static constexpr const char* hands[] = {"Not read yet", "Empty", "Totem", "Other item"};
    theme::live("Offhand", i18n::tr(hands[std::clamp(offhand.load(), 0, 3)]));
}

static const i18n::Entry german[] = {
    {"Protects your totems and hotbar.", "Schützt Totems und Hotbar."},
    {"Show a hint on the slot", "Hinweis am Slot zeigen"},
    {"Clicks held back", "Abgefangene Klicks"},
    {"Locked", "Gesperrt"},
    {"Offhand", "Offhand"},
    {"Not read yet", "Noch nicht gelesen"},
    {"Empty", "Leer"},
    {"Other item", "Anderes Item"},
    {"Keeps you from dropping items with Q, from moving them with the number keys and from misclicks around your totems. "
     "Every lock on its own.",
     "Schützt vor dem Wegwerfen mit Q, vor dem Verschieben mit den Zifferntasten und vor Fehlklicks rund um deine Totems. "
     "Jede Sperre einzeln."},
    {"Lock the drop key", "Wegwerf-Taste sperren"},
    {"Drop key", "Wegwerf-Taste"},
    {"Protects", "Schützt"},
    {"Every item", "Jedes Item"},
    {"Only what you fight with", "Nur, was du zum Kämpfen brauchst"},
    {"Chat and signs are never blocked. Turn a lock off for a moment to drop or sort items.",
     "Chat und Schilder sind nie gesperrt. Zum Wegwerfen oder Sortieren schalte die Sperre kurz aus."},
    {"Totems, crystals, anchors, pearls, apples, weapons, tools and armor stay, blocks and the rest can be dropped. In an "
     "open inventory the key stays locked.",
     "Totems, Crystals, Anker, Perlen, Äpfel, Waffen, Werkzeug und Rüstung bleiben, Blöcke und der Rest lassen sich "
     "wegwerfen. Im offenen Inventar bleibt die Taste gesperrt."},
    {"Lock the number keys in inventories", "Zifferntasten in Inventaren sperren"},
    {"The keys 1 to 9 move nothing while an inventory, a chest or a trade is open. Shift+click works as always.",
     "Die Tasten 1 bis 9 verschieben nichts, solange Inventar, Kiste oder Handel offen ist. Shift+Klick geht wie immer."},
    {"Only Shift+click around totems", "Bei Totems nur Shift+Klick"},
    {"While a totem is in sight, a plain click on a filled slot does nothing. Shift+click still moves totems, and once one is "
     "in your offhand also what you refill.",
     "Solange ein Totem zu sehen ist, macht ein einfacher Klick auf einen vollen Slot nichts. Shift+Klick bewegt weiter "
     "Totems, und sobald eins in der Offhand ist, auch das, was du nachfüllst."},
};
static const i18n::Table table(german);
