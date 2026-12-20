#include "Cost.hpp"
#include "Log.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <format>
#include <functional>
#include <string>
#include <vector>

namespace cost {

namespace {

struct Slot {
    std::atomic<const char*> where{nullptr};
    std::atomic<unsigned long long> ticks{0}, calls{0}, worst{0};
};

// a few dozen hook names and modules; a full table drops what does not fit
std::array<Slot, 128> slots;

Slot* find(const char* where) {
    size_t i = (reinterpret_cast<uintptr_t>(where) >> 3) % slots.size();
    for (size_t n = 0; n < slots.size(); n++, i = (i + 1) % slots.size()) {
        const char* seen = slots[i].where.load(std::memory_order_acquire);
        if (!seen && slots[i].where.compare_exchange_strong(seen, where, std::memory_order_acq_rel)) return &slots[i];
        if (seen == where) return &slots[i];
    }
    return nullptr;
}

double perMs() {
    static const double v = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return double(f.QuadPart) / 1000.0;
    }();
    return v;
}

}

void add(const char* where, long long ticks) {
    if (!where || ticks <= 0) return;
    Slot* s = find(where);
    if (!s) return;
    auto t = static_cast<unsigned long long>(ticks);
    s->ticks.fetch_add(t, std::memory_order_relaxed);
    s->calls.fetch_add(1, std::memory_order_relaxed);
    unsigned long long w = s->worst.load(std::memory_order_relaxed);
    while (t > w && !s->worst.compare_exchange_weak(w, t, std::memory_order_relaxed)) {
    }
}

void flush(unsigned frames) {
    struct Row {
        std::string name;
        unsigned long long ticks, calls, worst;
    };
    std::vector<Row> rows;
    for (auto& s : slots) {
        const char* where = s.where.load(std::memory_order_acquire);
        if (!where) continue;
        Row r{where, s.ticks.exchange(0, std::memory_order_relaxed), s.calls.exchange(0, std::memory_order_relaxed),
              s.worst.exchange(0, std::memory_order_relaxed)};
        if (!r.calls) continue;
        // the same name from two places in the code is one row
        auto same = std::ranges::find(rows, r.name, &Row::name);
        if (same == rows.end()) rows.push_back(std::move(r));
        else {
            same->ticks += r.ticks;
            same->calls += r.calls;
            same->worst = std::max(same->worst, r.worst);
        }
    }
    if (rows.empty()) return;
    std::ranges::sort(rows, std::greater{}, &Row::ticks);
    std::string line;
    double per = perMs();
    for (size_t i = 0; i < rows.size() && i < 12; i++) {
        const Row& r = rows[i];
        line += std::format("{}{} {:.3f} ms a frame, worst {:.2f} ms, {} calls", i ? "; " : "", r.name,
                            double(r.ticks) / per / double(std::max(1u, frames)), double(r.worst) / per, r.calls);
    }
    logger::info("cost by part over {} frames: {}", frames, line);
}

}
