#pragma once

#include <cstddef>
#include <cstdint>

// Times the game's own connection from the datagrams it sends and receives anyway. Facet never sends anything.
// The round trip is the time from one of the game's connection checks to the server's answer (see WebRtc.hpp), the
// same number WebRTC itself works with. A check goes out about every 2.5 s, more often while a connection settles.
namespace ping {

// network threads, right after the call returned; `peer` identifies the address, `us` is a microsecond clock;
// true for a datagram that carries game data
bool sent(const uint8_t* data, size_t size, uint32_t peer, uint64_t us);
// `peer` 0 when the socket call named no address
void received(const uint8_t* data, size_t size, uint32_t peer, uint64_t us);

struct Stats {
    // the server sent something within the last few seconds
    bool online = false;
    // milliseconds, below 0 while unknown; jitter is the mean step between the last answers
    float rtt = -1.f, jitter = -1.f;
    // percent: the server's records that never arrived over the last ten seconds, or the unanswered share of the last
    // checks (about a minute) where DTLS 1.3 hides the record numbers
    float loss = -1.f;
};

// one thread only (the overlay); takes in what the network threads saw since the last call
Stats update(uint64_t us);

// the round trip of the last checks, about two minutes, newest last; below 0 where no answer came
constexpr size_t historySize = 48;
const float* history();

struct Counts {
    uint64_t out = 0, in = 0, checks = 0, answers = 0;
    // datagrams that belong to no game connection, and the first byte of the last one sent
    uint64_t otherOut = 0, otherIn = 0;
    uint8_t otherFirst = 0;
};
Counts counts();

void reset();

}
