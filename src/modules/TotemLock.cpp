#include "TotemLock.hpp"
#include "ItemGlow.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "hook/Dx.hpp"
#include "hook/Input.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <vector>

namespace {

std::atomic<TotemLock*> self{nullptr};

struct Seen {
    totemlock::Rect r;
    ULONGLONG at;
};

// A screen draws each slot every frame, so a slot not drawn for this long is gone (screen closed, item moved).
constexpr ULONGLONG freshMs = 120;
constexpr ULONGLONG flashMs = 650;

std::mutex lock;
std::vector<Seen> slots;
totemlock::Rect flashRect{};
std::atomic<ULONGLONG> flashAt{0};
bool loggedFirst = false;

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

// Runs on whichever thread reads the mouse when a press starts. It reads only Facet's own copy of the slots.
bool test(int button) {
    TotemLock* m = self.load();
    if (!m || !m->enabled() || (button == 1 && !m->right()) || shiftDown()) return false;
    float x, y;
    if (!cursor(x, y)) return false;
    ULONGLONG now = GetTickCount64();
    std::scoped_lock g(lock);
    for (auto& s : slots) {
        if (now - s.at > freshMs) continue;
        if (x < s.r.x || y < s.r.y || x >= s.r.x + s.r.w || y >= s.r.y + s.r.h) continue;
        flashRect = s.r;
        flashAt = now;
        if (!loggedFirst) {
            loggedFirst = true;
            logger::info("totem lock: first plain click on a totem held back");
        }
        return true;
    }
    return false;
}

}

namespace totemlock {

bool listening() {
    TotemLock* m = self.load(std::memory_order_relaxed);
    return m && m->enabled() && !input::gameMouse();
}

void seen(const Rect& r) {
    ULONGLONG now = GetTickCount64();
    std::scoped_lock g(lock);
    std::erase_if(slots, [&](const Seen& s) { return now - s.at > freshMs; });
    for (auto& s : slots)
        if (std::fabs(s.r.x - r.x) < 0.5f && std::fabs(s.r.y - r.y) < 0.5f) {
            s = {r, now};
            return;
        }
    if (slots.size() < 64) slots.push_back({r, now});
}

}

TotemLock::TotemLock()
    : Module("Totem Lock",
             "In your inventory, chests and every other screen, a plain click on a totem does nothing, so you can't pick "
             "one up by accident before you press Shift. Shift+click works as always. Facet sends nothing itself: the "
             "click is simply not passed to the game, so it costs no FPS and adds no input delay.") {
    present("Totem Lock", "Totem", "lock", "Totems only move with Shift+click.");
    right_ = setting("right", true);
    flash_ = setting("flash", true);
    if (!ItemGlow::slotsReadable()) logger::warn("totem lock: item slots can't be read on this version, module stays grey");
    self = this;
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
    {
        std::scoped_lock g(lock);
        r = flashRect;
    }
    float t = float(GetTickCount64() - flashAt.load()) / float(flashMs);
    float alpha = 1.f - t * t;
    float px = std::max(1.f, r.px);
    ImVec2 a{r.x - px, r.y - px}, b{r.x + r.w + px, r.y + r.h + px};
    draw->AddRect(a, b, theme::accent(alpha), 3.f * px, 0, 1.6f * px);
    const char* label = i18n::tr("Shift");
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
    s["right"] = right_.load();
    s["flash"] = flash_.load();
    saved();
}

void TotemLock::drawSettings() {
    auto flag = [&](const char* label, std::atomic<bool>& value) {
        if (!theme::toggleRow(label, value)) return;
        value = !value;
        save();
    };
    flag("Right click too", right_);
    flag("Show a Shift hint on the slot", flash_);
    theme::stat("Clicks held back", std::to_string(input::swallowedClicks()));
    theme::hint("Works on every slot the game draws, the hotbar included. To pick a totem up by hand, hold Shift or turn the module off.");
}

static const i18n::Entry german[] = {
    {"Totems only move with Shift+click.", "Totems bewegen sich nur mit Shift+Klick."},
    {"In your inventory, chests and every other screen, a plain click on a totem does nothing, so you can't pick "
     "one up by accident before you press Shift. Shift+click works as always. Facet sends nothing itself: the "
     "click is simply not passed to the game, so it costs no FPS and adds no input delay.",
     "Im Inventar, in Kisten und jedem anderen Fenster passiert bei einem normalen Klick auf ein Totem nichts. So "
     "nimmst du keins aus Versehen auf, bevor du Shift drückst. Shift+Klick geht wie immer. Facet schickt selbst "
     "nichts: Der Klick wird nur nicht an das Spiel weitergegeben, das kostet keine FPS und keinen Input-Lag."},
    {"Right click too", "Auch Rechtsklick"},
    {"Show a Shift hint on the slot", "Shift-Hinweis am Slot zeigen"},
    {"Clicks held back", "Abgefangene Klicks"},
    {"Works on every slot the game draws, the hotbar included. To pick a totem up by hand, hold Shift or turn the module off.",
     "Gilt für jeden Slot, den das Spiel zeichnet, auch die Hotbar. Um ein Totem normal aufzunehmen, halte Shift oder schalte das Modul aus."},
};
static const i18n::Table table(german);
