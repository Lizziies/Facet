#include "Loading.hpp"

#include <algorithm>

namespace loading {

void Watch::add(const Sample& s) {
    // a sample from a new process or a counter that went back starts over
    if (!samples.empty() && (s.t <= samples.back().t || s.io < samples.back().io || s.cpu < samples.back().cpu)) samples.clear();
    samples.push_back(s);
    while (samples.size() > 2 && s.t - samples[1].t >= span) samples.pop_front();
}

bool Watch::calm() const {
    if (samples.size() < 2) return false;
    auto& first = samples.front();
    auto& last = samples.back();
    if (last.t - first.t < span) return false;
    if (last.io - first.io > ioLimit) return false;
    auto [low, high] = std::ranges::minmax(samples, {}, &Sample::committed);
    return high.committed - low.committed <= commitLimit;
}

Rates Watch::rates() const {
    Rates r;
    if (samples.empty()) return r;
    auto& last = samples.back();
    r.committedMB = double(last.committed) / (1 << 20);
    auto from = std::ranges::find_if(samples, [&](const Sample& s) { return last.t - s.t <= 2.0; });
    if (from == samples.end() || last.t - from->t <= 0) return r;
    double dt = last.t - from->t;
    r.ioMBs = double(last.io - from->io) / (1 << 20) / dt;
    r.cores = double(last.cpu - from->cpu) / 1e7 / dt;
    r.growthMBs = (double(last.committed) - double(from->committed)) / (1 << 20) / dt;
    return r;
}

}
