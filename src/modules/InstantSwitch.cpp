#include "InstantSwitch.hpp"
#include "core/Guard.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/Memory.hpp"
#include "hook/Hook.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"

#include <algorithm>
#include <atomic>

namespace {

// Per hand the game keeps an arm height, new and old; the first-person pass draws lerp(old, new, partial) as
// variable.player_arm_height and context.player_offhand_arm_height. Each tick: old = new, target = 0 when the held
// stack differs from the cached one and the item asks for a re-equip, else 1; new moves at most 0.4 towards the
// target, and the cached stack is replaced once new <= 0.1. So a switch takes about four ticks down and up again.
// 1.26.65: ItemInHandRenderer::tick (+0x5316140) does this itself, on the renderer (main +0xe4/+0xe8, offhand
// +0x18c/+0x190). 1.26.70 moved the state into a 0x150-byte entt component of the local player (type hash
// 0x4fa1c0ad, fetched by +0x35B8970), and the tick hands it to one update (+0x35503D0, its only caller) as rcx, with
// the player in rdx: main +0x9c/+0xa0, offhand +0x144/+0x148. Either way the first argument holds the heights.
using TickFn = void (*)(uintptr_t, uintptr_t);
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
// there would overwrite some other field.
bool looksRight(uintptr_t hands, Hand h) {
    float now = -1.f, before = -1.f;
    return h.ok() && mem::read(hands + h.now, now) && mem::read(hands + h.before, before) && height(now) && height(before);
}

// Starting the tick at height 0 lets a changed stack pass the <= 0.1 check right away, so the game swaps its
// cached item itself in this tick; an unchanged one only climbs to 0.4. Afterwards both heights go to 1.
bool lower(uintptr_t hands, Hand h) {
    if (!looksRight(hands, h)) return false;
    return mem::writeLive(hands + h.now, lowered);
}

void raise(uintptr_t hands, Hand h, float dip) {
    if (!looksRight(hands, h)) return;
    const bool switched = mem::get<float>(hands + h.now, raised) < 0.2f;
    mem::writeLive(hands + h.now, raised);
    mem::writeLive(hands + h.before, switched ? raised - dip : raised);
}

void tick(uintptr_t hands, uintptr_t player) {
    hook::Active active;
    if (!self || !self->enabled()) return original(hands, player);
    Hand main = self->mainHand() ? cachedMain : Hand{};
    Hand off = self->offhand() ? cachedOff : Hand{};
    bool lowMain = false, lowOff = false;
    guard::call("instant switch", [&] {
        lowMain = main.ok() && lower(hands, main);
        lowOff = off.ok() && lower(hands, off);
    });
    original(hands, player);
    guard::call("instant switch", [&] {
        const float dip = self->dip();
        if (lowMain) raise(hands, main, dip);
        if (lowOff) raise(hands, off, dip);
        static std::atomic<bool> told{false};
        if (lowMain || lowOff) logger::once(told, "instant switch: keeping the hand up");
    });
}

}

InstantSwitch::InstantSwitch()
    : Module("Instant Switch",
             "The new item is in your hand the moment you pick its slot, without the hand going down and up again. It only "
             "changes what you see and doesn't make you place faster.") {
    present("Instant Switch", "Combat", "switch", "Switch items without the hand dip.");
    self = this;
    const char* name = "ItemInHandRenderer::updateArms";
    uintptr_t fn = sigs::address(name);
    if (!fn) fn = sigs::address(name = "ItemInHandRenderer::tick");
    cachedMain = handAt("equip.main");
    cachedOff = handAt("equip.offhand");
    if (!fn || !cachedMain.ok() || !cachedOff.ok()) {
        logger::warn("instant switch: signature or arm height offsets not found, the module stays grey");
        return;
    }
    installed = hook::install(name, reinterpret_cast<void*>(fn), tick, &original);
    if (installed) logger::info("instant switch hook installed");
}

void InstantSwitch::readSettings() {
    main_ = setting("mainHand", true);
    off_ = setting("offhand", true);
    dip_ = std::clamp(setting("dip", 0), 0, 60);
}

bool InstantSwitch::available() const { return installed; }

void InstantSwitch::drawSettings() {
    flag("Main hand", main_, "mainHand");
    flag("Offhand", off_, "offhand", "With the offhand on, a new totem is there at once after a pop instead of rising into view.");
    if (main_ || off_)
        number("Small dip", dip_, "dip", 0, 60, dip_ ? "%d %%" : "Off",
               "The new item comes up from a little lower within a twentieth of a second, so you still notice the switch.");
}

static const i18n::Entry german[] = {
    {"Switch items without the hand dip.", "Item wechseln, Hand bleibt oben."},
    {"Main hand", "Haupthand"},
    {"Offhand", "Offhand"},
    {"With the offhand on, a new totem is there at once after a pop instead of rising into view.",
     "Mit Offhand ist nach einem Pop das neue Totem sofort da, statt erst hochzufahren."},
    {"The new item is in your hand the moment you pick its slot, without the hand going down and up again. It only changes "
     "what you see and doesn't make you place faster.",
     "Das neue Item ist sofort in der Hand, ohne dass sie erst runter und wieder hoch geht. Das ändert nur, was du siehst, "
     "und lässt dich nicht schneller placen."},
    {"Small dip", "Kleines Absenken"},
    {"The new item comes up from a little lower within a twentieth of a second, so you still notice the switch.",
     "Das neue Item kommt in einer zwanzigstel Sekunde ein kleines Stück hoch, so merkst du den Wechsel noch."},
};
static const i18n::Table table(german);
