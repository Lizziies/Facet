#include "Ping.hpp"
#include "WebRtc.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

namespace ping {

namespace {

constexpr uint64_t mask40 = (1ull << 40) - 1;
constexpr uint64_t maxRtt = 0x7FFFFF;
constexpr uint64_t offlineAfter = 3'000'000, staleAfter = 15'000'000, unansweredAfter = 2'500'000;
constexpr uint64_t switchAfter = 1'000'000, lossStepUs = 1'000'000;
constexpr size_t checkSlots = 32, sampleSlots = 64, jitterChecks = 8, lossChecks = 24;

// Written by the thread that sends. Whoever swaps the id for 0 owns the check: the receiving thread with its answer,
// or the overlay once it waited too long.
struct Check {
    std::atomic<uint64_t> id{0}, at{0};
    std::atomic<uint32_t> peer{0};
};
std::array<Check, checkSlots> checks{};
std::atomic<unsigned> checkHead{0};

// the address the game data goes to, and when the last of it went out
std::atomic<uint32_t> server{0};
std::atomic<uint64_t> lastOut{0}, lastIn{0};
// goes up with every new connection
std::atomic<uint32_t> connection{0};
// the server's record numbers: the highest seen and how many arrived
std::atomic<uint64_t> highest{0}, arrived{0};

// round trips handed from the receiving thread to the overlay: the arrival time (40 bits) over the round trip (23
// bits, in microseconds)
std::array<std::atomic<uint64_t>, sampleSlots> samples{};
std::atomic<uint64_t> sampleHead{0};

std::atomic<uint64_t> outCount{0}, inCount{0}, checkCount{0}, answerCount{0}, otherOutCount{0}, otherInCount{0};
std::atomic<uint8_t> otherFirst{0};

void count(std::atomic<uint64_t>& c) { c.fetch_add(1, std::memory_order_relaxed); }

// the overlay's side
struct Reader {
    uint64_t tail = 0, newest = 0;
    uint32_t connection = 0;
    float rtt = -1.f;
    uint64_t rttAt = 0;
    std::array<float, historySize> history{};
    size_t known = 0;
    struct Step {
        uint64_t highest = 0, arrived = 0;
    };
    std::array<Step, 11> steps{};
    size_t stepCount = 0;
    uint64_t stepAt = 0, lastUs = 0;

    void clear() {
        rtt = -1.f;
        rttAt = 0;
        history.fill(-1.f);
        known = stepCount = 0;
        stepAt = 0;
    }
    void add(float ms) {
        std::rotate(history.begin(), history.begin() + 1, history.end());
        history.back() = ms;
        known = std::min(known + 1, history.size());
    }
};
Reader reader;

uint32_t through(uint32_t peer, uint16_t channel) { return channel ? (peer ^ channel) * 16777619u | 1u : peer; }

void restart(uint64_t number) {
    highest.store(number, std::memory_order_relaxed);
    arrived.store(0, std::memory_order_relaxed);
    connection.fetch_add(1, std::memory_order_release);
}

void numbered(uint64_t number) {
    const uint64_t top = highest.load(std::memory_order_relaxed);
    // a new connection to the same address counts from the start again
    if (number + 512 < top) restart(number);
    else if (number > top) highest.store(number, std::memory_order_relaxed);
    count(arrived);
}

void answered(const webrtc::Datagram& g, uint64_t us) {
    const uint64_t id = webrtc::transaction(g.data);
    for (auto& c : checks) {
        uint64_t held = c.id.load(std::memory_order_acquire);
        if (held != id) continue;
        const uint64_t at = c.at.load(std::memory_order_relaxed);
        const uint32_t peer = c.peer.load(std::memory_order_relaxed);
        if (!c.id.compare_exchange_strong(held, 0, std::memory_order_relaxed)) return;
        // the game also checks paths it does not use in the end
        if (peer != server.load(std::memory_order_relaxed)) return;
        count(answerCount);
        const uint64_t i = sampleHead.fetch_add(1, std::memory_order_relaxed);
        samples[i % sampleSlots].store((us & mask40) << 23 | std::min(us > at ? us - at : 0, maxRtt), std::memory_order_release);
        return;
    }
}

float ms(uint64_t us) { return float(us) / 1000.f; }

void take(Reader& r, uint64_t v) {
    const uint64_t at = v >> 23;
    // a slot the network thread has not filled yet still holds a sample from an earlier lap
    if (at < r.newest) return;
    r.newest = at;
    r.rtt = ms(v & maxRtt);
    r.rttAt = at;
    r.add(r.rtt);
}

void giveUp(Reader& r, uint64_t us) {
    for (auto& c : checks) {
        uint64_t held = c.id.load(std::memory_order_acquire);
        if (!held) continue;
        const uint64_t at = c.at.load(std::memory_order_relaxed);
        const uint32_t peer = c.peer.load(std::memory_order_relaxed);
        if (us < at + unansweredAfter || !c.id.compare_exchange_strong(held, 0, std::memory_order_relaxed)) continue;
        if (peer == server.load(std::memory_order_relaxed)) r.add(-1.f);
    }
}

float jitterOf(const Reader& r) {
    float sum = 0.f;
    int n = 0;
    for (size_t i = r.history.size() - jitterChecks; i < r.history.size(); i++) {
        const float a = r.history[i - 1], b = r.history[i];
        if (a < 0.f || b < 0.f) continue;
        sum += std::fabs(b - a);
        n++;
    }
    return n >= 3 ? sum / float(n) : -1.f;
}

float unanswered(const Reader& r) {
    const size_t n = std::min(r.known, lossChecks);
    if (n < 8) return -1.f;
    return 100.f * float(std::count_if(r.history.end() - ptrdiff_t(n), r.history.end(), [](float v) { return v < 0.f; })) / float(n);
}

float lossOf(Reader& r, uint64_t us) {
    const Reader::Step now{highest.load(std::memory_order_relaxed), arrived.load(std::memory_order_relaxed)};
    if (!now.arrived) return unanswered(r);
    if (!r.stepAt || us >= r.stepAt + lossStepUs) {
        r.stepAt = us;
        if (r.stepCount == r.steps.size()) std::rotate(r.steps.begin(), r.steps.begin() + 1, r.steps.end());
        else r.stepCount++;
        r.steps[r.stepCount - 1] = now;
    }
    const auto &a = r.steps[0], &b = r.steps[r.stepCount - 1];
    const uint64_t expected = b.highest - a.highest, got = b.arrived - a.arrived;
    if (expected < 40) return -1.f;
    return got < expected ? 100.f * float(expected - got) / float(expected) : 0.f;
}

}

bool sent(const uint8_t* d, size_t n, uint32_t peer, uint64_t us) {
    const auto g = webrtc::unwrap(d, n);
    peer = through(peer, g.channel);
    switch (webrtc::kind(g.data, g.size)) {
    case webrtc::Kind::Check: {
        auto& c = checks[checkHead.fetch_add(1, std::memory_order_relaxed) % checkSlots];
        c.id.store(0, std::memory_order_relaxed);
        c.at.store(us, std::memory_order_relaxed);
        c.peer.store(peer, std::memory_order_relaxed);
        c.id.store(webrtc::transaction(g.data), std::memory_order_release);
        count(checkCount);
        return false;
    }
    case webrtc::Kind::Data:
        break;
    default:
        count(otherOutCount);
        otherFirst.store(g.size ? g.data[0] : 0, std::memory_order_relaxed);
        return false;
    }
    if (const uint32_t now = server.load(std::memory_order_relaxed); now != peer) {
        // someone who hosts a world for friends sends to several; the first one stays
        const uint64_t last = lastOut.load(std::memory_order_relaxed);
        if (now && us < last + switchAfter) return true;
        server.store(peer, std::memory_order_relaxed);
        restart(0);
    }
    lastOut.store(us, std::memory_order_relaxed);
    count(outCount);
    return true;
}

void received(const uint8_t* d, size_t n, uint32_t peer, uint64_t us) {
    const auto g = webrtc::unwrap(d, n);
    const auto k = webrtc::kind(g.data, g.size);
    if (k == webrtc::Kind::Answer) return answered(g, us);
    if (k == webrtc::Kind::Check) return;
    if (k == webrtc::Kind::Other) return count(otherInCount);
    if (peer && through(peer, g.channel) != server.load(std::memory_order_relaxed)) return;
    lastIn.store(us, std::memory_order_relaxed);
    count(inCount);
    webrtc::records(g.data, g.size, numbered);
}

Stats update(uint64_t us) {
    Reader& r = reader;
    us = std::max(us, r.lastUs);
    r.lastUs = us;
    if (const uint32_t now = connection.load(std::memory_order_acquire); now != r.connection) {
        r.connection = now;
        r.clear();
    }
    giveUp(r, us);
    const uint64_t head = sampleHead.load(std::memory_order_acquire);
    if (head - r.tail > sampleSlots) r.tail = head - sampleSlots;
    for (; r.tail < head; r.tail++) take(r, samples[r.tail % sampleSlots].load(std::memory_order_acquire));

    Stats s;
    const uint64_t in = lastIn.load(std::memory_order_relaxed);
    // the receiving thread may have stamped a datagram a moment after `us` was read
    s.online = in && (us < in || us - in < offlineAfter);
    if (!s.online) return s;
    if (r.rttAt && us < r.rttAt + staleAfter) s.rtt = r.rtt;
    s.jitter = jitterOf(r);
    s.loss = lossOf(r, us);
    return s;
}

const float* history() { return reader.history.data(); }

Counts counts() {
    auto now = [](const std::atomic<uint64_t>& c) { return c.load(std::memory_order_relaxed); };
    return {now(outCount), now(inCount), now(checkCount), now(answerCount), now(otherOutCount), now(otherInCount),
            otherFirst.load(std::memory_order_relaxed)};
}

void reset() {
    for (auto& c : checks) c.id.store(0, std::memory_order_relaxed);
    server.store(0, std::memory_order_relaxed);
    lastIn.store(0, std::memory_order_relaxed);
    lastOut.store(0, std::memory_order_relaxed);
    restart(0);
    reader = Reader{};
    reader.clear();
    reader.connection = connection.load(std::memory_order_relaxed);
    reader.tail = sampleHead.load(std::memory_order_acquire);
}

}
