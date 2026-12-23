#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

// What Facet reads of the datagrams the game exchanges with a server. Since Minecraft 26.60 that is NetherNet, a
// WebRTC data channel: DTLS records carry the game's packets, and next to them each side checks the connection with
// STUN requests (the game about every 2.5 s) that the other side answers at once with the same transaction id.
// Nothing here builds or changes a datagram. The header fields are big-endian and never encrypted.
namespace webrtc {

enum class Kind { Other, Check, Answer, Data };

inline uint16_t u16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }

struct Datagram {
    const uint8_t* data;
    size_t size;
    uint16_t channel;
};

// a relay (TURN) carries the same datagrams behind a channel number (0x4000 to 0x4FFF) and a length
inline Datagram unwrap(const uint8_t* d, size_t n) {
    if (n < 4 || d[0] < 0x40 || d[0] > 0x4F) return {d, n, 0};
    return {d + 4, std::min<size_t>(u16(d + 2), n - 4), u16(d)};
}

constexpr size_t stunHeader = 20;

inline bool stun(const uint8_t* d, size_t n) {
    return n >= stunHeader && d[0] < 4 && d[4] == 0x21 && d[5] == 0x12 && d[6] == 0xA4 && d[7] == 0x42;
}

// a check between the two ends names both in USERNAME; the requests that only ask a STUN server for the own address
// do not
inline bool named(const uint8_t* d, size_t n) {
    constexpr uint16_t username = 0x0006;
    for (size_t at = stunHeader; at + 4 <= n; at += 4 + ((u16(d + at + 2) + 3u) & ~3u))
        if (u16(d + at) == username) return true;
    return false;
}

inline Kind kind(const uint8_t* d, size_t n) {
    if (stun(d, n)) {
        // 0x0200 and 0x0300 are the short form Google's WebRTC may agree on (GOOG_PING)
        const uint16_t type = u16(d);
        if (type == 0x0200 || (type == 0x0001 && named(d, n))) return Kind::Check;
        if (type == 0x0101 || type == 0x0300) return Kind::Answer;
        return Kind::Other;
    }
    // application data in DTLS 1.2, then the encrypted records of DTLS 1.3
    if (n >= 13 && (d[0] == 23 || (d[0] & 0xE0) == 0x20)) return Kind::Data;
    return Kind::Other;
}

// 64 of the transaction id's 96 random bits, never 0
inline uint64_t transaction(const uint8_t* d) {
    uint64_t v = 0;
    std::memcpy(&v, d + 12, sizeof v);
    return v ? v : 1;
}

// The number of every DTLS 1.2 data record in a datagram. DTLS 1.3 encrypts its numbers, so there are none.
template <class F>
void records(const uint8_t* d, size_t n, F&& f) {
    for (size_t at = 0; at + 13 <= n && d[at] >= 20 && d[at] <= 23 && d[at + 1] == 0xFE; at += 13 + size_t(u16(d + at + 11))) {
        if (d[at] != 23) continue;
        uint64_t number = 0;
        for (int i = 5; i < 11; i++) number = number << 8 | d[at + i];
        f(number);
    }
}

}
