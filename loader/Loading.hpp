#pragma once

#include <cstdint>
#include <deque>

namespace loading {

// totals since the game started; t in seconds on any steady clock
struct Sample {
    double t = 0;
    uint64_t io = 0;
    uint64_t cpu = 0;
    uint64_t committed = 0;
};

struct Rates {
    double ioMBs = 0;
    double cores = 0;
    double committedMB = 0;
    double growthMBs = 0;
};

// Minecraft's loading screen reads its packs and grows by gigabytes, and a client still setting itself up reads its
// files and allocates too. Once the game sits in its main menu and every client in it is done, all of that stops.
class Watch {
public:
    void reset() { samples.clear(); }
    void add(const Sample& s);
    // the last span seconds read and wrote little and the commit charge stayed flat
    bool calm() const;
    // over the last two seconds, for the log
    Rates rates() const;

    static constexpr double span = 5.0;
    static constexpr uint64_t ioLimit = 8ull << 20;
    static constexpr uint64_t commitLimit = 64ull << 20;

private:
    std::deque<Sample> samples;
};

}
