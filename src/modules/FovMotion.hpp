#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace fov {
inline std::atomic<bool> tracking{false};
inline std::atomic<uint64_t> position{0};

// What stays of the game's own zoom: `fast` of a widening (sprinting, speed), `bow` of a narrowing. ratio is the game's
// field of view over the option's. A bow goes down to 0.85, the spyglass to a tenth; it is left alone, and between the
// two the curves meet so nothing jumps on the way.
inline float kept(float ratio, float fast, float bow) {
    constexpr float low = 0.78f, spyglass = 0.5f, high = 1.5f;
    if (!(ratio > spyglass)) return ratio;
    if (ratio >= 1.f) return 1.f + (std::min(ratio, high) - 1.f) * fast + std::max(ratio - high, 0.f);
    if (ratio >= low) return 1.f - (1.f - ratio) * bow;
    const float at = 1.f - (1.f - low) * bow;
    return spyglass + (at - spyglass) * (ratio - spyglass) / (low - spyglass);
}

struct Filter {
    float base{}, extra{}, previous{};
    uint64_t last{};
    bool ready{};

    float step(float target, float dt, uint64_t xy, int smoothMs, int degrees) {
        if (!(target >= 30 && target <= 130)) {
            ready = false;
            return target;
        }
        if (!ready || dt > .25f || dt < 0 || std::abs(target - previous) > 18) {
            ready = true;
            base = previous = target;
            last = xy;
            extra = 0;
            return target;
        }
        previous = target;
        // A time constant keeps the response independent of the frame rate.
        if (!smoothMs) base = target;
        else if (target != base) {
            base += (target - base) * (1.f - std::exp(-1000.f * dt / smoothMs));
            if (std::abs(target - base) < .001f) base = target;
        }
        if (!degrees) extra = 0;
        else if (dt > 0) {
            float dx = float(int32_t(uint32_t(xy) - uint32_t(last)));
            float dy = float(int32_t(uint32_t(xy >> 32) - uint32_t(last >> 32)));
            float distance = std::sqrt(dx * dx + dy * dy);
            float amount = distance > 4096 ? 0 : std::min(distance / (dt * 2400.f), 1.f);
            extra += (degrees * amount - extra) * (1.f - std::exp(-dt / .085f));
            if (!amount && extra < .001f) extra = 0;
        }
        last = xy;
        return std::min(130.f, base + extra);
    }
};
}
