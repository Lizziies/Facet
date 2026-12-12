#include "Equipment.hpp"
#include "Memory.hpp"
#include "core/Log.hpp"
#include "sig/Sigs.hpp"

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

}
