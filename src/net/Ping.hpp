#pragma once

#include <cstddef>
#include <cstdint>

// Times the game's own connection from the datagrams it sends and receives anyway. Facet never sends anything.
// Two round trips come out of it:
// - live: when the server acknowledges a datagram, the time since it went out. Every datagram is acknowledged, so
//   there are about twenty a second; the shortest one in each window is the network's round trip, because a
//   server may hold an ACK back for up to a tick.
// - server: RakNet's own connected ping, about every five seconds. The same number the server and other clients
//   show.
namespace ping {

// network threads, right after the call returned; `peer` identifies the address, `us` is a microsecond clock;
// true for a connected data datagram
bool sent(const uint8_t* data, size_t size, uint32_t peer, uint64_t us);
// `peer` 0 when the socket call named no address
void received(const uint8_t* data, size_t size, uint32_t peer, uint64_t us);

struct Stats {
    // a server sent something within the last few seconds
    bool online = false;
    // milliseconds, below 0 while unknown
    float live = -1.f, server = -1.f, jitter = -1.f;
    // share of datagrams lost on the way out and in over the last ten seconds, in percent
    float loss = -1.f;
};

// one thread only (the overlay); takes in what the network threads saw since the last call
Stats update(uint64_t us);

// the shortest live round trip of every eighth of a second, newest last; for the graph
constexpr size_t historySize = 48;
const float* history();

struct Counts {
    uint64_t out = 0, in = 0, acks = 0, pings = 0, pongs = 0, naksIn = 0, naksOut = 0;
};
Counts counts();

void reset();

}
