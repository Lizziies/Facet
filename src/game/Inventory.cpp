#include "Inventory.hpp"
#include "Equipment.hpp"
#include "Memory.hpp"
#include "World.hpp"
#include "core/Log.hpp"
#include "sig/Sigs.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <vector>

namespace inv {

namespace {

// 1.26.52 (read live in Monchi): the player actor keeps its PlayerInventory at +0x5b8, which holds the selected
// hotbar slot as an int at +0x10 and its 36-slot Inventory at +0xb8, whose ItemStacks (0x98 bytes, hotbar first)
// sit in the vector at +0x198; the count is the byte at ItemStack+0x22. 1.26.65 moved the PlayerInventory to
// +0x5e0. Updates shift these, so they are only where the search starts; what it accepts is checked here.
struct Layout {
    int player = -1, container = -1, items = -1, selected = -1, stride = 0;
    uintptr_t table = 0;
    bool ok() const { return stride > 0; }
};

// the search walks the player's fields a slice per tick, so no tick takes long
struct Search {
    std::vector<int> players, containers, vectors;
    size_t pa = 0, pb = 0;
    uintptr_t inventory = 0;
    int selected = -1;
    // a match the held stack could not confirm, taken when the pass ends without a better one
    Layout weak;
    int passes = 0;
};

// game thread only, like every function in this file
Layout layout;
Search search;
int countAt = -1;
// ticks until the count field is looked for again after a try that found nothing
int countWait = 0;
int misses = 0;
int restarts = 0;
std::atomic<bool> lost{false};

constexpr int maxPasses = 3;
// vector checks per tick while searching, well under a tenth of a millisecond
constexpr int budget = 2500;

bool inImage(uintptr_t p) {
    static uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    static size_t size = [] {
        auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        return size_t(reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew)->OptionalHeader.SizeOfImage);
    }();
    return p >= base && p < base + size;
}

// the hint first, then outwards from it in both directions
std::vector<int> around(int hint, int lo, int hi) {
    std::vector<int> out;
    if (hint < lo || hint >= hi) hint = lo;
    out.push_back(hint);
    for (int d = 8; hint - d >= lo || hint + d < hi; d += 8) {
        if (hint + d < hi) out.push_back(hint + d);
        if (hint - d >= lo) out.push_back(hint - d);
    }
    return out;
}

// A std::vector of exactly 36 ItemStacks: begin, end, capacity, and every element starting with the same ItemStack
// vtable in the game image (the one the hand slots use, once they are known).
bool slotVector(uintptr_t container, int at, uintptr_t table, int& stride) {
    std::array<uintptr_t, 3> v{};
    if (!mem::read(container + uintptr_t(at), v)) return false;
    uintptr_t b = v[0], e = v[1], cap = v[2];
    if (!b || e <= b || cap < e || (e - b) % slotCount) return false;
    uintptr_t s = (e - b) / slotCount;
    if (s < 0x60 || s > 0x180 || s % 8) return false;
    uintptr_t t = mem::pointer(b);
    if (!inImage(t) || (table && t != table)) return false;
    for (int i = 1; i < slotCount; i++)
        if (mem::pointer(b + uintptr_t(i) * s) != t) return false;
    stride = int(s);
    return true;
}

void startSearch() {
    search = {};
    search.players = around(sigs::offset("player.inventory", 0x5e0), 0x200, 0x1400);
    search.containers = around(sigs::offset("inventory.container", 0xb8), 0x18, 0x200);
    search.vectors = around(sigs::offset("inventory.items", 0x198), 0x8, 0x400);
}

void accept(const Layout& l, bool proven) {
    layout = l;
    misses = 0;
    logger::info("inventory: player +0x{:X} > +0x{:X} > +0x{:X}, {} slots of 0x{:X} bytes, selected slot at +0x{:X}{}", l.player,
                 l.container, l.items, slotCount, l.stride, l.selected, proven ? ", the held stack is one of them" : ", not confirmed by the held stack");
}

// one slice of the search; true once a layout is taken
bool step(uintptr_t player, uintptr_t held) {
    Search& s = search;
    if (s.players.empty()) startSearch();
    int selectedAt = sigs::offset("inventory.selected", 0x10);
    uintptr_t table = equip::stackTable();
    if (!table && held && inImage(mem::pointer(held))) table = mem::pointer(held);
    int work = 0;
    while (work < budget) {
        if (s.pa >= s.players.size()) {
            if (s.weak.ok()) {
                accept(s.weak, false);
                return true;
            }
            int passes = s.passes + 1;
            startSearch();
            s.passes = passes;
            if (passes >= maxPasses) {
                lost = true;
                logger::warn("inventory: the player's slots were not found, item counter stays grey");
            }
            return false;
        }
        int a = s.players[s.pa];
        if (s.pb == 0) {
            s.inventory = mem::pointer(player + uintptr_t(a));
            s.selected = s.inventory ? mem::get<int>(s.inventory + uintptr_t(selectedAt), -1) : -1;
            work++;
            if (!s.inventory || !inImage(mem::pointer(s.inventory)) || s.selected < 0 || s.selected > 8) {
                s.pa++;
                continue;
            }
        }
        if (s.pb >= s.containers.size()) {
            s.pa++;
            s.pb = 0;
            continue;
        }
        int b = s.containers[s.pb++];
        uintptr_t container = mem::pointer(s.inventory + uintptr_t(b));
        work++;
        if (!container || !inImage(mem::pointer(container))) continue;
        for (int v : s.vectors) {
            work++;
            int stride = 0;
            if (!slotVector(container, v, table, stride)) continue;
            uintptr_t first = mem::pointer(container + uintptr_t(v));
            Layout l{a, b, v, selectedAt, stride, mem::pointer(first)};
            // the game's own answer for the main hand is the selected slot's stack
            bool proven = held && held == first + uintptr_t(s.selected) * uintptr_t(stride);
            if (proven || !held) {
                accept(l, proven);
                return true;
            }
            if (!s.weak.ok()) s.weak = l;
        }
    }
    return false;
}

// The count byte: every stack with an item holds at least one, every empty one none. A field other than the
// known one also needs a stack of more than one, so a flag byte can't pass for it.
void learnCount(uintptr_t first, int stride) {
    if (countWait > 0) {
        countWait--;
        return;
    }
    bool any = false;
    for (int i = 0; i < slotCount && !any; i++) any = item(first + uintptr_t(i) * uintptr_t(stride)) != 0;
    if (!any) return;
    countWait = 40;
    // an empty slot may still point at the air item
    bool air[slotCount]{};
    for (int i = 0; i < slotCount; i++) {
        uintptr_t it = item(first + uintptr_t(i) * uintptr_t(stride));
        air[i] = it && equip::itemId(it) == "minecraft:air";
    }
    int hint = sigs::offset("stack.count", 0x22);
    std::vector<int> tries{hint};
    for (int o = 0x10; o < 0x48; o++)
        if (o != hint) tries.push_back(o);
    for (int at : tries) {
        int filled = 0, many = 0;
        bool ok = true;
        for (int i = 0; i < slotCount && ok; i++) {
            uintptr_t stack = first + uintptr_t(i) * uintptr_t(stride);
            int c = mem::get<uint8_t>(stack + uintptr_t(at), 0xFF);
            if (!item(stack) || air[i]) {
                ok = c == 0;
                continue;
            }
            ok = c >= 1 && (at == hint || c <= 64);
            filled++;
            many += c > 1;
        }
        if (!ok || !filled || (at != hint && (many == 0 || filled < 3))) continue;
        countAt = at;
        logger::info("inventory: item count at stack +0x{:X}, checked on {} filled slots", at, filled);
        return;
    }
}

}

uintptr_t item(uintptr_t stack) {
    int at = sigs::offset("stack.item", 8);
    return stack ? mem::pointer(mem::pointer(stack + uintptr_t(at))) : 0;
}

int count(uintptr_t stack) {
    if (!item(stack)) return 0;
    if (countAt < 0) return -1;
    return mem::get<uint8_t>(stack + uintptr_t(countAt), 0);
}

bool broken() { return lost.load(std::memory_order_relaxed); }

bool ready() { return layout.ok(); }

bool slots(uintptr_t player, uintptr_t held, Slots& out) {
    if (lost || !player) return false;
    if (!layout.ok() && !step(player, held)) return false;
    uintptr_t inventory = mem::pointer(player + uintptr_t(layout.player));
    uintptr_t container = inventory ? mem::pointer(inventory + uintptr_t(layout.container)) : 0;
    std::array<uintptr_t, 2> v{};
    int selected = inventory ? mem::get<int>(inventory + uintptr_t(layout.selected), -1) : -1;
    bool ok = container && mem::read(container + uintptr_t(layout.items), v) && v[1] - v[0] == uintptr_t(slotCount) * uintptr_t(layout.stride) &&
              mem::pointer(v[0]) == layout.table && selected >= 0 && selected <= 8;
    if (!ok) {
        // between worlds the slots are briefly gone; a layout that stays wrong is searched for again
        if (++misses > 400 && restarts < 2) {
            restarts++;
            layout = {};
            startSearch();
            logger::info("inventory: the slots moved, searching again");
        }
        return false;
    }
    misses = 0;
    if (countAt < 0) learnCount(v[0], layout.stride);
    out = {v[0], layout.stride, selected};
    return true;
}

bool Tally::read(uintptr_t player, std::span<int> sums, int* held) {
    game::Ref self = equip::refOf(player);
    equip::ready(self);
    Slots s;
    if (!slots(player, ready() ? 0 : world::carriedItem(player), s)) return false;
    // a world change can bring the same player and Item addresses back for other things; there is always a gap
    // of more than a second without ticks between two worlds
    const ULONGLONG now = GetTickCount64();
    if (player != player_ || now - readAt_ > 1000) {
        item_.fill(0);
        kind_.fill(-1);
        player_ = player;
    }
    readAt_ = now;
    std::fill(sums.begin(), sums.end(), 0);
    bool unknown = false;
    auto add = [&](size_t slot, uintptr_t stack) {
        uintptr_t it = item(stack);
        if (!it) {
            item_[slot] = 0;
            return -1;
        }
        if (item_[slot] != it) {
            item_[slot] = it;
            kind_[slot] = kindOf_(it);
        }
        int kind = kind_[slot];
        if (kind < 0 || size_t(kind) >= sums.size()) return kind;
        int c = count(stack);
        if (c < 0) unknown = true;
        else sums[size_t(kind)] += c;
        return kind;
    };
    for (int i = 0; i < slotCount; i++) {
        int kind = add(size_t(i), s.first + uintptr_t(i) * uintptr_t(s.stride));
        if (held && i == s.selected) *held = kind;
    }
    if (uintptr_t offhand = equip::offhandStack(self)) add(size_t(slotCount), offhand);
    // without the count field every sum would be wrong
    return !unknown;
}

}
