#pragma once

#include "Memory.hpp"
#include "sig/Sigs.hpp"

#include <cstdint>
#include <string_view>

// Entities live in an entt registry. Its pool map is a dense_map: buckets of node indices and a packed vector of
// 32-byte nodes (next index, component type hash, pool pointer). A pool keeps sparse pages of (version | position)
// and payload pages of components. Ids are 18 bits of entity and 14 of version. The layout is read from the game's
// own lookups (1.26.65: GameMode code around +0x2E7120); the sizes come from sigs.json.
namespace ecs {

constexpr uint32_t typeHash(std::string_view name) {
    uint32_t h = 0x811c9dc5;
    for (char c : name) h = (h ^ uint8_t(c)) * 0x01000193;
    return h;
}

struct Layout {
    int buckets, nodes, sparse, payload, sparsePage, payloadPage;
    bool ok() const { return buckets >= 0 && nodes >= 0 && sparse >= 0 && payload >= 0 && sparsePage > 0 && payloadPage > 0; }
};

inline Layout layout() {
    return {sigs::offset("registry.buckets"), sigs::offset("registry.nodes"), sigs::offset("pool.sparse"),
            sigs::offset("pool.payload"), sigs::offset("pool.sparsePage"), sigs::offset("pool.payloadPage")};
}

inline uintptr_t pool(const Layout& l, uintptr_t reg, uint32_t hash) {
    if (!reg || !l.ok()) return 0;
    uintptr_t b0 = mem::pointer(reg + l.buckets), b1 = mem::pointer(reg + l.buckets + 8);
    uintptr_t nodes = mem::pointer(reg + l.nodes);
    size_t count = (b1 - b0) / 8;
    uintptr_t nodesEnd = mem::pointer(reg + l.nodes + 8);
    if (!b0 || b1 < b0 || !nodes || nodesEnd < nodes || !count || count > (1u << 20) || (count & (count - 1))) return 0;
    size_t nodeCount = (nodesEnd - nodes) / 32;
    uint64_t idx = mem::get<uint64_t>(b0 + (hash & (count - 1)) * 8, ~0ull);
    for (int guard = 0; idx < nodeCount && guard < 64; guard++) {
        uintptr_t node = nodes + idx * 32;
        if (mem::get<uint32_t>(node + 8) == hash) return mem::pointer(node + 0x10);
        idx = mem::get<uint64_t>(node, ~0ull);
    }
    return 0;
}

// The packed vector contains live IDs up to end, then unused capacity. Invalid offsets fail closed.
struct Packed {
    uintptr_t begin = 0;
    size_t count = 0;
};

inline Packed packed(uintptr_t pool, int offset) {
    if (!pool || offset < 0) return {};
    uintptr_t v[3]{};
    if (!mem::read(pool + uintptr_t(offset), v) || !v[0] || v[1] < v[0] || v[2] < v[1] ||
        ((v[0] | v[1] | v[2]) & 3) || (v[1] - v[0]) / 4 > 0x40000) return {};
    return {v[0], (v[1] - v[0]) / 4};
}

inline bool contains(const Layout& l, uintptr_t pool, uint32_t id) {
    if (!pool || !l.ok()) return false;
    uint32_t entity = id & 0x3ffff;
    uintptr_t s0 = mem::pointer(pool + l.sparse), s1 = mem::pointer(pool + l.sparse + 8);
    size_t page = entity / uint32_t(l.sparsePage);
    if (!s0 || s1 < s0 || page >= (s1 - s0) / 8) return false;
    uintptr_t sparse = mem::pointer(s0 + page * 8);
    if (!sparse) return false;
    uint32_t entry = mem::get<uint32_t>(sparse + (entity % uint32_t(l.sparsePage)) * 4, ~0u);
    return (entry ^ (id & 0xfffc0000u)) <= 0x3fffeu;
}

inline uintptr_t component(const Layout& l, uintptr_t pool, uint32_t id, int stride) {
    if (!pool || stride <= 0 || !l.ok()) return 0;
    uint32_t entity = id & 0x3ffff;
    uintptr_t s0 = mem::pointer(pool + l.sparse), s1 = mem::pointer(pool + l.sparse + 8);
    size_t page = entity / uint32_t(l.sparsePage);
    if (!s0 || s1 < s0 || page >= (s1 - s0) / 8) return 0;
    uintptr_t sparse = mem::pointer(s0 + page * 8);
    if (!sparse) return 0;
    uint32_t entry = mem::get<uint32_t>(sparse + (entity % uint32_t(l.sparsePage)) * 4, ~0u);
    if ((entry ^ (id & 0xfffc0000u)) > 0x3fffeu) return 0;
    uint32_t pos = entry & 0x3ffff;
    // the payload page vector is checked like the sparse one: a page past its end is some other heap pointer, and
    // Crystal Optimizer writes through what this returns
    uintptr_t p0 = mem::pointer(pool + l.payload), p1 = mem::pointer(pool + l.payload + 8);
    size_t payloadPage = pos / uint32_t(l.payloadPage);
    if (!p0 || p1 < p0 || payloadPage >= (p1 - p0) / 8) return 0;
    uintptr_t data = mem::pointer(p0 + payloadPage * 8);
    return data ? data + (pos % uint32_t(l.payloadPage)) * uintptr_t(stride) : 0;
}

}
