#include "OffhandTorch.hpp"
#include "core/Lang.hpp"
#include "game/HostPlayer.hpp"
#include "game/World.hpp"
#include "hook/Input.hpp"
#include "ui/Bind.hpp"
#include "ui/Theme.hpp"
#include "ui/Toast.hpp"

#include <algorithm>
#include <iterator>

namespace {

using torches::Done;

constexpr int actionSlot = 3;
constexpr const char* kinds[] = {"Any", "Torch", "Soul torch", "Redstone torch", "Copper torch"};
constexpr const char* rooms[] = {"Leave it there", "Swap, but keep a totem", "Always swap"};

std::atomic<OffhandTorch*> self{nullptr};

const char* lineOf(Done done, bool search) {
    switch (done) {
    case Done::held: return "Torch in the offhand";
    case Done::back: return "Torch put away";
    case Done::swapped: return "Swapped with your offhand";
    case Done::noTorch: return search ? "No torch in your inventory" : "Hold a torch first";
    case Done::taken: return "Something else is in your offhand";
    case Done::full: return "No free slot in your inventory";
    default: return "Didn't work, nothing was moved";
    }
}

}

OffhandTorch::OffhandTorch()
    : Module("Offhand Torch",
             "One key puts a torch into your offhand and takes it back again. Only in a world of your own: on servers, Realms "
             "and in other players' worlds it locks itself.") {
    present("Offhand Torch", "Utility", "dynlight", "A torch in the offhand, in your own world.");
    self = this;
    world::onTick([this](uintptr_t player) { if (enabled()) host::look(player); }, "Offhand Torch tick");
}

OffhandTorch::~OffhandTorch() {
    input::setActionKey(actionSlot, 0, true, false, nullptr);
    self = nullptr;
}

bool OffhandTorch::available() const { return host::ready(); }

void OffhandTorch::onEnable() { sync(); }

void OffhandTorch::onDisable() {
    input::setActionKey(actionSlot, 0, true, false, nullptr);
    host::watch(host::Who::torch, false);
}

void OffhandTorch::readSettings() {
    key_ = std::clamp(setting("key", int('G')), 0, 254);
    search_ = setting("search", true);
    first_ = std::clamp(setting("first", 0), 0, int(std::size(kinds)) - 1);
    room_ = std::clamp(setting("room", 1), 0, int(std::size(rooms)) - 1);
    cards_ = setting("cards", true);
    sync();
}

void OffhandTorch::sync() {
    const bool on = enabled() && available();
    host::watch(host::Who::torch, on);
    input::setActionKey(actionSlot, key_.load(), true, on, [](bool down) {
        if (OffhandTorch* m = self.load(); down && m) m->press();
    });
}

void OffhandTorch::press() {
    if (!host::playing()) return;
    if (host::here()) host::ask({search_.load(), torches::Kind(first_.load()), torches::Room(room_.load())});
    else locked_ = true;
}

void OffhandTorch::work() {
    if (!enabled()) return;
    if (const Done done = host::take(); done != Done::nothing) done_ = done;
}

bool OffhandTorch::draws() const { return locked_.load(std::memory_order_relaxed) || done_.load(std::memory_order_relaxed) != Done::nothing; }

void OffhandTorch::onFrame(ImDrawList*) {
    const Done done = done_.exchange(Done::nothing);
    const bool locked = locked_.exchange(false);
    if (!cards_.load()) return;
    if (locked) toast::tell(this, i18n::tr("Locked: this isn't your own world"));
    else if (done != Done::nothing) toast::tell(this, i18n::tr(lineOf(done, search_)));
}

void OffhandTorch::drawSettings() {
    if (enabled() && available()) {
        const bool playing = host::playing(), here = host::here();
        theme::live("This world", i18n::tr(!playing ? "Not in a world" : here ? "Your own, ready" : "Locked"), here ? theme::good(1.f) : 0);
        if (playing && !here) theme::warning("This world runs on a server or on another player's PC, so the module does nothing here and sends nothing.");
    }
    if (int vk = bind::holdRow(this, "Torch key"); vk > 0) {
        key_ = vk;
        settings()["key"] = vk;
        saved();
        sync();
    }
    theme::hint("Minecraft doesn't let you place a torch from the offhand. Together with Dynamic Lights it lights your way.");

    theme::heading("Torches");
    flag("Take them from the inventory", search_, "search", "Off, only the torch in your main hand goes into the offhand.");
    if (search_) pick("Which one first", "first", kinds, first_);

    theme::heading("If the offhand is full");
    pick(nullptr, "room", rooms, room_);
    theme::hint("After a swap, the same key brings the other item back.");

    const theme::Aside more("More");
    flag("Card in the corner", cards_, "cards", "Says what happened, or why nothing did.");
}

static const i18n::Entry german[] = {
    {"A torch in the offhand, in your own world.", "Fackel in der Offhand, in deiner Welt."},
    {"Any", "Egal welche"},
    {"Torch", "Fackel"},
    {"Soul torch", "Seelenfackel"},
    {"Redstone torch", "Redstone-Fackel"},
    {"Copper torch", "Kupferfackel"},
    {"Leave it there", "Liegen lassen"},
    {"Swap, but keep a totem", "Tauschen, außer Totem"},
    {"Always swap", "Immer tauschen"},
    {"Torch in the offhand", "Fackel in der Offhand"},
    {"Torch put away", "Fackel weggesteckt"},
    {"Swapped with your offhand", "Mit der Offhand getauscht"},
    {"No torch in your inventory", "Keine Fackel im Inventar"},
    {"Hold a torch first", "Nimm erst eine Fackel in die Hand"},
    {"Something else is in your offhand", "In der Offhand liegt schon etwas"},
    {"No free slot in your inventory", "Kein freier Platz im Inventar"},
    {"Didn't work, nothing was moved", "Hat nicht geklappt, nichts wurde bewegt"},
    {"Locked: this isn't your own world", "Gesperrt: nicht deine eigene Welt"},
    {"This world", "Diese Welt"},
    {"Not in a world", "Nicht in einer Welt"},
    {"Your own, ready", "Deine eigene, bereit"},
    {"Locked", "Gesperrt"},
    {"Torch key", "Fackel-Taste"},
    {"Torches", "Fackeln"},
    {"Take them from the inventory", "Aus dem Inventar nehmen"},
    {"If the offhand is full", "Wenn die Offhand belegt ist"},
    {"Card in the corner", "Karte in der Ecke"},
    {"Minecraft doesn't let you place a torch from the offhand. Together with Dynamic Lights it lights your way.",
     "Minecraft lässt dich keine Fackel aus der Offhand setzen. Zusammen mit Dynamic Lights leuchtet sie dir den Weg."},
    {"One key puts a torch into your offhand and takes it back again. Only in a world of your own: on servers, Realms and in "
     "other players' worlds it locks itself.",
     "Eine Taste legt eine Fackel in deine Offhand und nimmt sie wieder heraus. Nur in deiner eigenen Welt: Auf Servern, "
     "Realms und in Welten anderer Spieler sperrt sich das Modul von selbst."},
    {"This world runs on a server or on another player's PC, so the module does nothing here and sends nothing.",
     "Diese Welt läuft auf einem Server oder auf dem PC eines anderen Spielers. Deshalb macht das Modul hier nichts und "
     "sendet nichts."},
    {"Off, only the torch in your main hand goes into the offhand.", "Aus: Nur die Fackel in deiner Haupthand wandert in die Offhand."},
    {"Which one first", "Welche zuerst"},
    {"After a swap, the same key brings the other item back.", "Nach einem Tausch holt dieselbe Taste das andere Item zurück."},
    {"Says what happened, or why nothing did.", "Sagt, was passiert ist oder warum nichts passiert ist."},
};
static const i18n::Table table(german);
