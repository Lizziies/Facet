#include "Ping.hpp"
#include "RakNet.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

namespace ping {

namespace {

constexpr uint64_t mask40 = (1ull << 40) - 1;
constexpr uint64_t maxRtt = 0x7FFFFF;
constexpr uint64_t liveWindow = 500'000, staleAfter = 2'000'000, offlineAfter = 3'000'000;
constexpr uint64_t bucketUs = 125'000, lossStepUs = 1'000'000;
constexpr size_t sentSlots = 1024, pingSlots = 16, sampleSlots = 256;

// Written by the thread that sends, read and cleared by the one that receives. A slot holds the datagram number in
// its top 24 bits and the send time in microseconds below.
std::array<std::atomic<uint64_t>, sentSlots> sentAt{};
std::array<std::atomic<uint64_t>, pingSlots> pingAt{};
std::atomic<unsigned> pingHead{0};
std::atomic<uint32_t> server{0};
std::atomic<uint64_t> lastIn{0};

// round trips handed from the receiving thread to the overlay: bit 63 marks a connected ping, then the arrival
// time (40 bits) and the round trip (23 bits, in microseconds)
std::array<std::atomic<uint64_t>, sampleSlots> samples{};
std::atomic<uint64_t> sampleHead{0};

std::atomic<uint64_t> outCount{0}, inCount{0}, ackCount{0}, pingCount{0}, pongCount{0}, nakInCount{0}, nakOutCount{0};

struct Sample {
    uint64_t at = 0, rtt = 0;
};

// the overlay's side
struct Reader {
    uint64_t tail = 0, newest = 0;
    std::array<Sample, 128> acks{};
    size_t ackHead = 0;
    float server = -1.f;
    uint64_t serverAt = 0;
    std::array<float, historySize> history{};
    uint64_t bucketStart = 0;
    float bucketMin = -1.f;
    struct Step {
        uint64_t out = 0, in = 0, lost = 0;
    };
    std::array<Step, 11> steps{};
    size_t stepCount = 0;
    uint64_t stepAt = 0, lastUs = 0;
};
Reader reader;

uint32_t keyOf(const uint8_t* p, size_t bytes) {
    uint64_t v = 0;
    for (size_t i = 0; i < bytes; i++) v = v << 8 | p[i];
    return uint32_t(v & 0xFFFFFF);
}

void push(bool pong, uint64_t at, uint64_t rtt) {
    const uint64_t v = uint64_t(pong) << 63 | (at & mask40) << 23 | std::min(rtt, maxRtt);
    const uint64_t i = sampleHead.fetch_add(1, std::memory_order_relaxed);
    samples[i % sampleSlots].store(v, std::memory_order_release);
}

uint64_t span(uint32_t first, uint32_t last) { return std::min<uint64_t>((last - first) & 0xFFFFFF, 511) + 1; }

void acked(const uint8_t* d, size_t n, uint64_t us) {
    ackCount.fetch_add(1, std::memory_order_relaxed);
    uint64_t best = ~0ull;
    raknet::records(d, n, [&](uint32_t first, uint32_t last) {
        const uint64_t count = span(first, last);
        for (uint64_t i = 0; i < count; i++) {
            const uint32_t seq = (first + uint32_t(i)) & 0xFFFFFF;
            auto& slot = sentAt[seq % sentSlots];
            uint64_t v = slot.load(std::memory_order_relaxed);
            if (!v || v >> 40 != seq) continue;
            // a repeated ACK finds the slot empty
            if (!slot.compare_exchange_strong(v, 0, std::memory_order_relaxed)) continue;
            best = std::min(best, (us - (v & mask40)) & mask40);
        }
    });
    if (best <= maxRtt) push(false, us, best);
}

void ponged(const uint8_t* body, size_t len, uint64_t us) {
    const size_t half = len >= 16 ? 8 : 4;
    if (len < half * 2) return;
    pongCount.fetch_add(1, std::memory_order_relaxed);
    const uint32_t key = keyOf(body, half);
    for (auto& slot : pingAt) {
        uint64_t v = slot.load(std::memory_order_relaxed);
        if (!v || v >> 40 != key) continue;
        if (!slot.compare_exchange_strong(v, 0, std::memory_order_relaxed)) return;
        const uint64_t rtt = (us - (v & mask40)) & mask40;
        if (rtt <= maxRtt) push(true, us, rtt);
        return;
    }
}

uint64_t lost(const uint8_t* d, size_t n) {
    uint64_t total = 0;
    raknet::records(d, n, [&](uint32_t first, uint32_t last) { total += span(first, last); });
    return total;
}

float ms(uint64_t us) { return float(us) / 1000.f; }

void take(Reader& r, uint64_t v) {
    const uint64_t at = v >> 23 & mask40, rtt = v & maxRtt;
    // a slot the sender has not filled yet still holds a sample from an earlier lap
    if (at < r.newest) return;
    r.newest = at;
    if (v >> 63) {
        r.server = ms(rtt);
        r.serverAt = at;
        return;
    }
    r.acks[r.ackHead++ % r.acks.size()] = {at, rtt};
}

float shortest(const Reader& r, uint64_t since) {
    uint64_t best = ~0ull;
    for (auto& s : r.acks)
        if (s.at && s.at >= since) best = std::min(best, s.rtt);
    return best == ~0ull ? -1.f : ms(best);
}

void roll(Reader& r, uint64_t us, bool online) {
    if (!r.bucketStart) {
        r.bucketStart = us;
        r.history.fill(-1.f);
    }
    float now = shortest(r, us >= liveWindow ? us - liveWindow : 0);
    if (now >= 0.f && (r.bucketMin < 0.f || now < r.bucketMin)) r.bucketMin = now;
    while (us - r.bucketStart >= bucketUs) {
        r.bucketStart += bucketUs;
        std::rotate(r.history.begin(), r.history.begin() + 1, r.history.end());
        r.history.back() = online ? r.bucketMin : -1.f;
        r.bucketMin = -1.f;
        if (us - r.bucketStart > bucketUs * historySize) r.bucketStart = us;
    }
}

// the mean step between neighbouring eighths of a second over the last five seconds
float jitterOf(const Reader& r) {
    float sum = 0.f;
    int n = 0;
    for (size_t i = r.history.size() - 40; i < r.history.size(); i++) {
        float a = r.history[i - 1], b = r.history[i];
        if (a < 0.f || b < 0.f) continue;
        sum += std::fabs(b - a);
        n++;
    }
    return n >= 8 ? sum / float(n) : -1.f;
}

float lossOf(Reader& r, uint64_t us) {
    if (!r.stepAt || us >= r.stepAt + lossStepUs) {
        r.stepAt = us;
        Reader::Step s{outCount.load(std::memory_order_relaxed), inCount.load(std::memory_order_relaxed),
                       nakInCount.load(std::memory_order_relaxed) + nakOutCount.load(std::memory_order_relaxed)};
        if (r.stepCount < r.steps.size()) r.steps[r.stepCount++] = s;
        else {
            std::rotate(r.steps.begin(), r.steps.begin() + 1, r.steps.end());
            r.steps.back() = s;
        }
    }
    if (r.stepCount < 2) return -1.f;
    const auto& a = r.steps[0];
    const auto& b = r.steps[r.stepCount - 1];
    const uint64_t moved = b.out - a.out + b.in - a.in;
    if (moved < 40) return -1.f;
    return std::min(100.f, 100.f * float(b.lost - a.lost) / float(moved));
}

}

bool sent(const uint8_t* d, size_t n, uint32_t peer, uint64_t us) {
    const auto k = raknet::kind(d, n);
    if (k == raknet::Kind::Nak) {
        nakOutCount.fetch_add(lost(d, n), std::memory_order_relaxed);
        return false;
    }
    if (k != raknet::Kind::Data) return false;
    server.store(peer, std::memory_order_relaxed);
    outCount.fetch_add(1, std::memory_order_relaxed);
    const uint32_t seq = raknet::sequence(d);
    sentAt[seq % sentSlots].store(uint64_t(seq) << 40 | (us & mask40), std::memory_order_relaxed);
    raknet::frames(d, n, [&](uint8_t id, const uint8_t* body, size_t len) {
        if (id != raknet::connectedPing || len < 4) return;
        pingCount.fetch_add(1, std::memory_order_relaxed);
        const uint64_t key = keyOf(body, len >= 8 ? 8 : 4);
        pingAt[pingHead.fetch_add(1, std::memory_order_relaxed) % pingSlots].store(key << 40 | (us & mask40), std::memory_order_relaxed);
    });
    return true;
}

void received(const uint8_t* d, size_t n, uint32_t peer, uint64_t us) {
    if (peer && peer != server.load(std::memory_order_relaxed)) return;
    const auto k = raknet::kind(d, n);
    if (k == raknet::Kind::Other) return;
    lastIn.store(us, std::memory_order_relaxed);
    if (k == raknet::Kind::Ack) return acked(d, n, us);
    if (k == raknet::Kind::Nak) {
        nakInCount.fetch_add(lost(d, n), std::memory_order_relaxed);
        return;
    }
    inCount.fetch_add(1, std::memory_order_relaxed);
    raknet::frames(d, n, [&](uint8_t id, const uint8_t* body, size_t len) {
        if (id == raknet::connectedPong) ponged(body, len, us);
    });
}

Stats update(uint64_t us) {
    Reader& r = reader;
    us = std::max(us, r.lastUs);
    r.lastUs = us;
    const uint64_t head = sampleHead.load(std::memory_order_acquire);
    if (head - r.tail > sampleSlots) r.tail = head - sampleSlots;
    for (; r.tail < head; r.tail++) take(r, samples[r.tail % sampleSlots].load(std::memory_order_acquire));

    Stats s;
    const uint64_t in = lastIn.load(std::memory_order_relaxed);
    // the receiving thread may have stamped a datagram a moment after `us` was read
    s.online = in && (us < in || us - in < offlineAfter);
    roll(r, us, s.online);
    if (!s.online) return s;
    s.live = shortest(r, us >= liveWindow ? us - liveWindow : 0);
    if (s.live < 0.f) s.live = shortest(r, us >= staleAfter ? us - staleAfter : 0);
    if (r.serverAt && (us < r.serverAt || us - r.serverAt < 30'000'000)) s.server = r.server;
    s.jitter = jitterOf(r);
    s.loss = lossOf(r, us);
    return s;
}

const float* history() { return reader.history.data(); }

Counts counts() {
    return {outCount.load(std::memory_order_relaxed),  inCount.load(std::memory_order_relaxed),
            ackCount.load(std::memory_order_relaxed),  pingCount.load(std::memory_order_relaxed),
            pongCount.load(std::memory_order_relaxed), nakInCount.load(std::memory_order_relaxed),
            nakOutCount.load(std::memory_order_relaxed)};
}

void reset() {
    for (auto& s : sentAt) s.store(0, std::memory_order_relaxed);
    for (auto& s : pingAt) s.store(0, std::memory_order_relaxed);
    lastIn.store(0, std::memory_order_relaxed);
    reader = Reader{};
    reader.tail = sampleHead.load(std::memory_order_acquire);
}

}
