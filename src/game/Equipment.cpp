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
};

std::atomic<bool> broken{false};
std::mutex itemsLock;
Items items;
// the local player's containers can still be empty right after joining, so a miss is only final after this many tries
int attemptsLeft = 200;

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
    if (broken || !self.registry) return false;
    {
        std::scoped_lock g(itemsLock);
        if (items.at >= 0) return true;
    }
    // learn() touches game memory and logs, so it runs without holding itemsLock
    Items found;
    if (learn(self, found)) {
        std::scoped_lock g(itemsLock);
        if (items.at < 0) items = found;
        return true;
    }
    if (--attemptsLeft > 0) return false;
    broken = true;
    logger::warn("equipment: hand slots not found, the offhand stays unknown");
    return false;
}

Hand offhand(const game::Ref& player) {
    if (broken || !player.registry) return Hand::Unknown;
    Items it;
    {
        std::scoped_lock g(itemsLock);
        if (items.at < 0) return Hand::Unknown;
        it = items;
    }
    auto l = ecs::layout();
    int handAt = sigs::offset("equipment.hand"), itemAt = sigs::offset("stack.item");
    if (handAt < 0 || itemAt < 0) return Hand::Unknown;
    uintptr_t component = ecs::component(l, ecs::pool(l, player.registry, equipmentComponent), player.id, it.component);
    if (!component) return Hand::Unknown;
    uintptr_t hand = mem::pointer(component + handAt);
    uintptr_t b = mem::pointer(hand + it.at), e = mem::pointer(hand + it.at + 8);
    if (!hand || !b || e < b || e - b != uintptr_t(it.stride) * 2) return Hand::Unknown;
    uintptr_t item = mem::pointer(mem::pointer(b + uintptr_t(offhandSlot) * it.stride + itemAt));
    if (!item) return Hand::Empty;
    std::string id = itemId(item);
    if (id.empty()) return Hand::Unknown;
    return id == "minecraft:totem_of_undying" ? Hand::Totem : id == "minecraft:air" ? Hand::Empty : Hand::Other;
}

}
