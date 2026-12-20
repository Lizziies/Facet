#pragma once

#include <algorithm>
#include <cmath>

namespace orbit {

// Relative world yaw and local pitch, preserving the game's roll. A zero delta passes the quaternion through.
inline bool rotate(const float (&q)[4], float yaw, float pitch, float (&out)[4]) {
    const auto& [x, y, z, w] = q;
    float norm = x*x + y*y + z*z + w*w;
    if (!(norm > 0.99f && norm < 1.01f) || !std::isfinite(yaw) || !std::isfinite(pitch)) return false;
    constexpr float rad = 0.01745329252f;
    float base = std::asin(std::clamp(2.f * (y*z - x*w), -1.f, 1.f));
    float delta = std::clamp(base + pitch * rad, -89.9f * rad, 89.9f * rad) - base;
    float sy = std::sin(-yaw * rad * 0.5f), cy = std::cos(yaw * rad * 0.5f);
    float sp = std::sin(-delta * 0.5f), cp = std::cos(delta * 0.5f);
    float a = cy*x + sy*z, b = cy*y + sy*w, c = cy*z - sy*x, d = cy*w - sy*y;
    out[0] = a*cp + d*sp;
    out[1] = b*cp + c*sp;
    out[2] = c*cp - b*sp;
    out[3] = d*cp - a*sp;
    return true;
}

}
