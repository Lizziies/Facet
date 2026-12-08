#include "PopMath.hpp"

#include <algorithm>
#include <cmath>

namespace pop {

float curve(float t) {
    constexpr float pi = 3.14159265f;
    float t2 = t * t, t3 = t2 * t;
    float eased = 10.25f * t3 * t2 - 24.95f * t2 * t2 + 25.5f * t3 - 13.8f * t2 + 4.f * t;
    return (50.f + 175.f * std::sin(eased * pi)) / 225.f;
}

float remap(float elapsed, float duration) { return elapsed / std::max(0.05f, duration); }

void reshape(const float in[4], float out[4], float scale, float x, float y) {
    float shift[2] = {x, y};
    for (int axis = 0; axis < 2; axis++) {
        float lo = in[axis * 2], hi = in[axis * 2 + 1];
        float span = hi - lo;
        if (span == 0.f) {
            out[axis * 2] = lo;
            out[axis * 2 + 1] = hi;
            continue;
        }
        float a = 2.f / span * scale;
        float b = -(lo + hi) / span + shift[axis];
        float c = -b / a, half = 1.f / a;
        out[axis * 2] = c - half;
        out[axis * 2 + 1] = c + half;
    }
}

}
