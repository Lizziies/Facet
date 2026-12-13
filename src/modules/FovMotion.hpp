#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace fov {
inline std::atomic<bool> tracking{false};
inline std::atomic<uint64_t> position{0};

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
