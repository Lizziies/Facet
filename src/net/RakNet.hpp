#pragma once

#include <cstddef>
#include <cstdint>

// What Facet reads of the RakNet datagrams the game sends and receives, to time its connection. Nothing here
// builds or changes a datagram. Multi-byte header fields are big-endian except the 24-bit numbers, which RakNet
// writes little-endian.
namespace raknet {

enum class Kind { Other, Data, Ack, Nak };

// bit 7 marks a connected datagram (offline messages like unconnected pings have it clear), bit 6 an ACK, bit 5
// a NAK when bit 6 is clear
inline Kind kind(const uint8_t* d, size_t n) {
    if (n < 4 || !(d[0] & 0x80)) return Kind::Other;
    if (d[0] & 0x40) return Kind::Ack;
    if (d[0] & 0x20) return Kind::Nak;
    return Kind::Data;
}

inline uint32_t u24(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16; }

inline uint32_t sequence(const uint8_t* d) { return u24(d + 1); }

// Every whole frame of a data datagram, as its first payload byte (the message id) and its payload. Stops at the
// first frame that does not fit, so a cut datagram only loses its tail. Split frames are left out: their payload
// is part of a larger message.
template <class F>
void frames(const uint8_t* d, size_t n, F&& f) {
    size_t at = 4;
    while (at + 3 <= n) {
        const uint8_t flags = d[at];
        const unsigned reliability = flags >> 5;
        const bool split = flags & 0x10;
        const size_t bytes = ((size_t(d[at + 1]) << 8 | d[at + 2]) + 7) >> 3;
        at += 3;
        if (reliability == 2 || reliability == 3 || reliability == 4 || reliability == 6 || reliability == 7) at += 3;
        if (reliability == 1 || reliability == 4) at += 3;
        if (reliability == 1 || reliability == 3 || reliability == 4 || reliability == 7) at += 4;
        if (split) at += 10;
        if (!bytes || at + bytes > n) return;
        if (!split) f(d[at], d + at + 1, bytes - 1);
        at += bytes;
    }
}

// The ranges of datagram numbers an ACK or NAK holds. A record starts with a byte that is non-zero for a single
// number (RakLib and Cloudburst write 1, RakNet's own bit writer 0x80), then the first and, for a range, the last
// number. ACKs with bit 5 set carry a 4-byte arrival rate first.
template <class F>
void records(const uint8_t* d, size_t n, F&& f) {
    size_t at = 1;
    if ((d[0] & 0x60) == 0x60) at += 4;
    if (at + 2 > n) return;
    unsigned count = unsigned(d[at]) << 8 | d[at + 1];
    at += 2;
    for (; count && at + 4 <= n; count--) {
        const bool single = d[at] != 0;
        const uint32_t first = u24(d + at + 1);
        at += 4;
        uint32_t last = first;
        if (!single) {
            if (at + 3 > n) return;
            last = u24(d + at);
            at += 3;
        }
        f(first, last);
    }
}

constexpr uint8_t connectedPing = 0x00, connectedPong = 0x03;

}
