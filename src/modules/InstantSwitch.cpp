#include "InstantSwitch.hpp"
#include "core/Guard.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Memory.hpp"
#include "hook/Hook.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"

namespace {

// ItemInHandRenderer::tick (1.26.65: +0x5316140) takes only the renderer and runs once per client tick, on the
// thread that owns the renderer. Per hand it keeps an arm height, new and old (main hand +0xe4/+0xe8, offhand
// +0x18c/+0x190); the first-person pass draws lerp(old, new, partial) as variable.player_arm_height and
// context.player_offhand_arm_height. Each tick: old = new, target = 0 when the held stack differs from the cached
// one (+0x48 main, +0xf0 offhand) and the item asks for a re-equip, else 1; new moves at most 0.4 towards the target,
// and the cached stack is replaced once new <= 0.1. So a switch takes about four ticks down and up again.
using TickFn = void (*)(uintptr_t);
TickFn original = nullptr;
bool installed = false;
InstantSwitch* self = nullptr;

constexpr float lowered = 0.f;
constexpr float raised = 1.f;

struct Hand {
    int now = -1, before = -1;
    bool ok() const { return now >= 0; }
};

Hand cachedMain{};
Hand cachedOff{};

Hand handAt(const char* name) {
    int now = sigs::offset(name);
    return now < 0 ? Hand{} : Hand{now, now + 4};
}

bool height(float v) { return v >= 0.f && v <= 1.f; }

// Both heights only ever hold 0 to 1. Anything else means the offsets belong to another version, and writing
// there would overwrite some other field of the renderer.
bool looksRight(uintptr_t renderer, Hand h) {
    float now = -1.f, before = -1.f;
    return h.ok() && mem::read(renderer + h.now, now) && mem::read(renderer + h.before, before) && height(now) && height(before);
}

// Starting the tick at height 0 lets a changed stack pass the <= 0.1 check right away, so the game swaps its
// cached item itself in this tick; an unchanged one only climbs to 0.4. Afterwards both heights go to 1.
bool lower(uintptr_t renderer, Hand h) {
    if (!looksRight(renderer, h)) return false;
    return mem::write(renderer + h.now, lowered);
}

void raise(uintptr_t renderer, Hand h) {
    if (!looksRight(renderer, h)) return;
    mem::write(renderer + h.now, raised);
    mem::write(renderer + h.before, raised);
}

void tick(uintptr_t renderer) {
    hook::Active active;
    if (!self || !self->enabled()) return original(renderer);
    Hand main = self->mainHand() ? cachedMain : Hand{};
    Hand off = self->offhand() ? cachedOff : Hand{};
    bool lowMain = false, lowOff = false;
    guard::call("instant switch", [&] {
        lowMain = main.ok() && lower(renderer, main);
        lowOff = off.ok() && lower(renderer, off);
    });
    original(renderer);
    guard::call("instant switch", [&] {
        if (lowMain) raise(renderer, main);
        if (lowOff) raise(renderer, off);
    });
}

}

InstantSwitch::InstantSwitch()
    : Module("Instant Switch",
             "Skips the animation where the hand goes down and comes back up when you switch items. The crystal, "
             "anchor or totem is in your hand the moment you pick its slot. Only changes what you see, sends "
             "nothing and doesn't make you place faster.") {
    present("Instant Switch", "Visual", "switch", "No hand dip when you switch items.");
    self = this;
    main_ = setting("mainHand", true);
    off_ = setting("offhand", true);
    uintptr_t fn = sigs::address("ItemInHandRenderer::tick");
    cachedMain = handAt("equip.main");
    cachedOff = handAt("equip.offhand");
    if (!fn || !cachedMain.ok() || !cachedOff.ok()) {
        logger::warn("instant switch: signature or arm height offsets not found, the module stays grey");
        return;
    }
    installed = hook::install("ItemInHandRenderer::tick", reinterpret_cast<void*>(fn), tick, &original);
    if (installed) logger::info("instant switch hook installed");
}

bool InstantSwitch::available() const { return installed; }

void InstantSwitch::drawSettings() {
    bool changed = false;
    if (theme::toggleRow("Main hand", main_)) {
        main_ = !main_;
        changed = true;
    }
    if (theme::toggleRow("Offhand", off_)) {
        off_ = !off_;
        changed = true;
    }
    theme::hint("With the offhand on, a new totem is there at once after a pop instead of rising into view.");
    if (!changed) return;
    settings()["mainHand"] = main_.load();
    settings()["offhand"] = off_.load();
    saved();
}

static const i18n::Entry german[] = {
    {"No hand dip when you switch items.", "Kein Absenken der Hand beim Item-Wechsel."},
    {"Skips the animation where the hand goes down and comes back up when you switch items. The crystal, anchor or "
     "totem is in your hand the moment you pick its slot. Only changes what you see, sends nothing and doesn't make "
     "you place faster.",
     "Überspringt die Animation, bei der die Hand beim Item-Wechsel runter und wieder hoch geht. Crystal, Anchor oder "
     "Totem sind in der Hand, sobald du den Slot wählst. Ändert nur, was du siehst, sendet nichts und lässt dich nicht "
     "schneller placen."},
    {"Main hand", "Haupthand"},
    {"Offhand", "Offhand"},
    {"With the offhand on, a new totem is there at once after a pop instead of rising into view.",
     "Mit Offhand ist nach einem Pop das neue Totem sofort da, statt erst hochzufahren."},
};
static const i18n::Table table(german);
