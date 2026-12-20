#include "Equipment.hpp"
#include "Ecs.hpp"
#include "Memory.hpp"
#include "core/Log.hpp"
#include "sig/Sigs.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>

namespace equip {

namespace {

// Items are rebuilt with every world, so an address can come back as another item. The HashedString's hash in front
// of the name tells a reused address apart.
struct Name {
    uint64_t hash;
    std::string id;
};
std::mutex nameLock;
std::unordered_map<uintptr_t, Name> names;
std::atomic<int> nameAt{-1};

// HashedString keeps FNV-1 (64 bit, multiply then xor) of its text in front of it; "totem_of_undying" hashes to
// 0x71d28a73df3219f5, the constant the item registry builds it with. A matching hash proves the offset.
uint64_t fnv1(const std::string& s) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (unsigned char c : s) h = (h * 0x100000001b3ull) ^ c;
    return h;
}

// MSVC std::string: buffer or pointer, size at +0x10, capacity at +0x18
bool readName(uintptr_t item, int at, uint64_t& hash, std::string& out) {
    uintptr_t s = item + at;
    if (at < 8 || !mem::read(s - 8, hash)) return false;
    size_t size = mem::get<size_t>(s + 0x10, 0), cap = mem::get<size_t>(s + 0x18, 0);
    if (size == 0 || size > 96 || cap < size) return false;
    out.assign(size, '\0');
    return mem::readBytes(cap >= 16 ? mem::pointer(s) : s, out.data(), size);
}

// If an update moves the name, the first HashedString in the item whose hash fits and whose text is a full
// identifier takes its place for the rest of the session.
int findName(uintptr_t item) {
    uint64_t hash = 0;
    std::string s;
    for (int at = 8; at < 0x400; at += 8)
        if (readName(item, at, hash, s) && s.starts_with("minecraft:") && fnv1(s) == hash) return at;
    return -1;
}


constexpr uint32_t equipmentComponent = ecs::typeHash("ActorEquipmentComponent");
constexpr int offhandSlot = 1;

struct Items {
    int component = 0, at = -1, stride = 0;
    uintptr_t table = 0;
};

std::atomic<bool> gaveUp{false};
std::mutex itemsLock;
Items items;
// The local player's containers can still be empty right after joining. Several modules ask every tick, so only
// one try per tick counts; after 200 misses (10 s) the next round of tries starts 30 s later.
std::atomic<ULONGLONG> nextTry{0};
std::atomic<int> attemptsLeft{200};

bool inImage(uintptr_t p) {
    static uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    static size_t size = [] {
        auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        return size_t(reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew)->OptionalHeader.SizeOfImage);
    }();
    return p >= base && p < base + size;
}

// Every ItemStack in a SimpleContainer's vector starts with the same vtable inside the game image.
int slotStride(uintptr_t container, int at, int count) {
    uintptr_t b = mem::pointer(container + at), e = mem::pointer(container + at + 8), c = mem::pointer(container + at + 16);
    if (!b || e <= b || c < e || e - b > 0x1000 || (e - b) % count) return 0;
    int stride = int((e - b) / count);
    if (stride < 0x60 || stride > 0x180 || stride % 8) return 0;
    uintptr_t table = mem::pointer(b);
    if (!inImage(table)) return 0;
    for (int i = 1; i < count; i++)
        if (mem::pointer(b + uintptr_t(i) * stride) != table) return 0;
    return stride;
}

// The two hand slots are checked against the local player's armor slots, which may include a fifth body slot.
bool learnSlots(uintptr_t component, Items& out) {
    int handAt = sigs::offset("equipment.hand"), armorAt = sigs::offset("equipment.armor");
    if (handAt < 0 || armorAt < 0) return false;
    uintptr_t hand = mem::pointer(component + handAt);
    uintptr_t armor = mem::pointer(component + armorAt);
    if (!hand || !armor) return false;
    int want = sigs::offset("container.items");
    int stride = 0;
    auto fits = [&](int o) {
        stride = slotStride(hand, o, 2);
        return stride && (slotStride(armor, o, 4) == stride || slotStride(armor, o, 5) == stride);
    };
    int found = want >= 0 && fits(want) ? want : -1;
    for (int o = 0x8; found < 0 && o < 0x300; o += 8)
        if (fits(o)) found = o;
    if (found < 0) return false;
    logger::info("equipment: hand slots at +0x{:X}, item stack is 0x{:X} bytes", found, stride);
    out.at = found;
    out.stride = stride;
    out.table = mem::pointer(mem::pointer(hand + found));
    return true;
}

// The component holds one unique_ptr<SimpleContainer> per equipment group (hand, armor, body), so its size moves
// when Mojang adds a group. A wrong size lands on another entity's component, which is why it is checked here.
bool learn(const game::Ref& player, Items& out) {
    auto l = ecs::layout();
    if (!l.ok()) return false;
    uintptr_t pool = ecs::pool(l, player.registry, equipmentComponent);
    int want = sigs::offset("ActorEquipmentComponent");
    int tried[4]{}, count = 0;
    for (int size : {want, 16, 24, 32}) {
        if (size <= 0 || std::find(tried, tried + count, size) != tried + count) continue;
        tried[count++] = size;
        uintptr_t component = ecs::component(l, pool, player.id, size);
        if (component && learnSlots(component, out)) {
            if (size != want) logger::info("equipment: component is {} bytes, not {}", size, want);
            out.component = size;
            return true;
        }
    }
    return false;
}

}

// Item+0x120 is a HashedString (1.26.65 and 1.26.70): the hash, then the name at +0x128
std::string itemId(uintptr_t item) {
    if (!item) return {};
    int at = nameAt.load(std::memory_order_relaxed);
    if (at < 0) at = sigs::offset("item.name");
    uint64_t hash = 0;
    if (at < 8 || !mem::read(item + at - 8, hash)) return {};
    {
        std::scoped_lock g(nameLock);
        if (auto it = names.find(item); it != names.end() && it->second.hash == hash) return it->second.id;
    }
    std::string name;
    bool read = readName(item, at, hash, name);
    if (!read || fnv1(name) != hash) {
        int found = findName(item);
        std::string moved;
        uint64_t movedHash = 0;
        if (found >= 0 && readName(item, found, movedHash, moved)) {
            name = moved;
            hash = movedHash;
            if (nameAt.exchange(found, std::memory_order_relaxed) != found)
                logger::info("item names: found at item +0x{:X}", found);
        } else if (!read || !name.starts_with("minecraft:")) {
            name.clear();
        }
    }
    {
        std::scoped_lock g(nameLock);
        if (names.size() > 4096) names.clear();
        names[item] = {hash, name};
    }
    return name;
}

game::Ref refOf(uintptr_t actor) {
    int reg = sigs::offset("actor.registry"), id = sigs::offset("actor.id");
    if (!actor || reg < 0 || id < 0) return {};
    return {mem::pointer(actor + reg), mem::get<uint32_t>(actor + id)};
}

bool ready(const game::Ref& self) {
    if (!self.registry) return false;
    {
        std::scoped_lock g(itemsLock);
        if (items.at >= 0) return true;
    }
    const ULONGLONG now = GetTickCount64();
    ULONGLONG due = nextTry.load();
    if (now < due || !nextTry.compare_exchange_strong(due, now + 45)) return false;
    // learn() touches game memory and logs, so it runs without holding itemsLock
    Items found;
    if (learn(self, found)) {
        std::scoped_lock g(itemsLock);
        if (items.at < 0) items = found;
        return true;
    }
    if (attemptsLeft.fetch_sub(1) > 1) return false;
    attemptsLeft = 200;
    nextTry = now + 30000;
    if (!gaveUp.exchange(true)) logger::warn("equipment: hand slots not found yet, the offhand stays unknown until they are");
    return false;
}

uintptr_t offhandStack(const game::Ref& player) {
    if (!player.registry) return 0;
    Items it;
    {
        std::scoped_lock g(itemsLock);
        if (items.at < 0) return 0;
        it = items;
    }
    auto l = ecs::layout();
    int handAt = sigs::offset("equipment.hand");
    if (handAt < 0) return 0;
    uintptr_t component = ecs::component(l, ecs::pool(l, player.registry, equipmentComponent), player.id, it.component);
    if (!component) return 0;
    uintptr_t hand = mem::pointer(component + handAt);
    uintptr_t b = mem::pointer(hand + it.at), e = mem::pointer(hand + it.at + 8);
    if (!hand || !b || e < b || e - b != uintptr_t(it.stride) * 2) return 0;
    return b + uintptr_t(offhandSlot) * it.stride;
}

uintptr_t stackTable() {
    std::scoped_lock g(itemsLock);
    return items.at >= 0 ? items.table : 0;
}

Hand offhand(const game::Ref& player) {
    uintptr_t stack = offhandStack(player);
    int itemAt = sigs::offset("stack.item");
    if (!stack || itemAt < 0) return Hand::Unknown;
    uintptr_t item = mem::pointer(mem::pointer(stack + itemAt));
    if (!item) return Hand::Empty;
    std::string id = itemId(item);
    if (id.empty()) return Hand::Unknown;
    return id == "minecraft:totem_of_undying" ? Hand::Totem : id == "minecraft:air" ? Hand::Empty : Hand::Other;
}

uintptr_t armorStack(const game::Ref& player, int slot) {
    if (!player.registry || slot < 0 || slot > 3) return 0;
    Items it;
    {
        std::scoped_lock g(itemsLock);
        if (items.at < 0) return 0;
        it = items;
    }
    auto l = ecs::layout();
    int armorAt = sigs::offset("equipment.armor");
    if (armorAt < 0) return 0;
    uintptr_t component = ecs::component(l, ecs::pool(l, player.registry, equipmentComponent), player.id, it.component);
    if (!component) return 0;
    uintptr_t armor = mem::pointer(component + armorAt);
    uintptr_t b = armor ? mem::pointer(armor + it.at) : 0;
    uintptr_t e = armor ? mem::pointer(armor + it.at + 8) : 0;
    if (!b || e <= b) return 0;
    size_t count = (e - b) / uintptr_t(it.stride);
    if ((e - b) % uintptr_t(it.stride) != 0 || count < 4 || count > 6) return 0;
    return b + uintptr_t(slot) * uintptr_t(it.stride);
}

namespace {

int maxDurabilityFor(std::string_view id) {
    if (id.starts_with("minecraft:")) id.remove_prefix(10);
    // Armor
    if (id == "leather_helmet") return 55;
    if (id == "leather_chestplate") return 80;
    if (id == "leather_leggings") return 75;
    if (id == "leather_boots") return 65;
    if (id == "golden_helmet") return 77;
    if (id == "golden_chestplate") return 112;
    if (id == "golden_leggings") return 105;
    if (id == "golden_boots") return 91;
    if (id == "chainmail_helmet" || id == "iron_helmet") return 165;
    if (id == "chainmail_chestplate" || id == "iron_chestplate") return 240;
    if (id == "chainmail_leggings" || id == "iron_leggings") return 225;
    if (id == "chainmail_boots" || id == "iron_boots") return 195;
    if (id == "turtle_helmet") return 275;
    if (id == "diamond_helmet") return 363;
    if (id == "diamond_chestplate") return 528;
    if (id == "diamond_leggings") return 495;
    if (id == "diamond_boots") return 429;
    if (id == "netherite_helmet") return 407;
    if (id == "netherite_chestplate") return 592;
    if (id == "netherite_leggings") return 555;
    if (id == "netherite_boots") return 481;
    if (id == "elytra") return 432;
    // Weapons & Tools
    if (id == "bow") return 384;
    if (id == "crossbow") return 465;
    if (id == "shield") return 336;
    if (id == "trident") return 250;
    if (id == "mace") return 500;
    if (id == "shears") return 238;
    if (id == "flint_and_steel") return 64;
    if (id == "fishing_rod") return 384;
    if (id == "brush") return 64;
    auto endsWith = [&](std::string_view suf) { return id.size() >= suf.size() && id.substr(id.size() - suf.size()) == suf; };
    if (endsWith("_sword") || endsWith("_pickaxe") || endsWith("_axe") || endsWith("_shovel") || endsWith("_hoe")) {
        if (id.starts_with("wooden_")) return 59;
        if (id.starts_with("golden_")) return 32;
        if (id.starts_with("stone_")) return 131;
        if (id.starts_with("iron_")) return 250;
        if (id.starts_with("diamond_")) return 1561;
        if (id.starts_with("netherite_")) return 2031;
    }
    return 0;
}

bool readStdString(uintptr_t s, std::string& out) {
    size_t sz = mem::get<size_t>(s + 0x10, ~size_t(0)), cap = mem::get<size_t>(s + 0x18, 0);
    if (sz == 0 || sz > 64 || cap < sz || cap > 4096) return false;
    uintptr_t ptr = cap >= 16 ? mem::pointer(s) : s;
    if (!ptr) return false;
    out.resize(sz);
    return mem::readBytes(ptr, out.data(), sz);
}

// Walks CompoundTag's MSVC std::map<std::string, CompoundTagVariant> for key "Damage" (IntTag / ShortTag).
int readDamageTag(uintptr_t compoundTag, int maxDur) {
    if (!compoundTag) return 0;
    uintptr_t head = mem::pointer(compoundTag + 8);
    if (!head) return 0;
    uintptr_t node = mem::pointer(head + 8);
    std::string key;
    for (int depth = 0; node && node != head && depth < 48; depth++) {
        if (mem::get<uint8_t>(node + 0x19, 1) != 0) break;
        if (!readStdString(node + 0x20, key)) break;
        int cmp = key.compare("Damage");
        if (cmp == 0) {
            // CompoundTagVariant holds an inline Tag subclass (vtable at +0x40, value at +0x48)
            int32_t dmg = mem::get<int32_t>(node + 0x48, 0);
            if (dmg >= 0 && dmg <= maxDur) return dmg;
            int16_t sdmg = mem::get<int16_t>(node + 0x48, 0);
            if (sdmg >= 0 && sdmg <= maxDur) return sdmg;
            return 0;
        }
        node = mem::pointer(node + (cmp < 0 ? 0x10 : 0x00));
    }
    return 0;
}

}

Durability durability(uintptr_t stack) {
    int itemAt = sigs::offset("stack.item", 8);
    int tagAt = sigs::offset("stack.tag", 16);
    if (!stack || itemAt < 0) return {};
    uintptr_t item = mem::pointer(mem::pointer(stack + uintptr_t(itemAt)));
    if (!item) return {};
    std::string id = itemId(item);
    int maxDur = maxDurabilityFor(id);
    if (maxDur <= 0) return {};
    int dmg = 0;
    if (tagAt >= 0) {
        uintptr_t tag = mem::pointer(stack + uintptr_t(tagAt));
        if (tag) dmg = readDamageTag(tag, maxDur);
    }
    return {std::clamp(maxDur - dmg, 0, maxDur), maxDur, true};
}

}
