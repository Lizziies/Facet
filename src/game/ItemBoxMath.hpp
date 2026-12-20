#pragma once

#include "RenderHooks.hpp"

#include <algorithm>
#include <cmath>

// Pure math for the Item Physics hitbox follow: the world AABB of a dropped item's box rotated by
// Ry(yaw) * Rx(tilt) and scaled like Item Physics draws it. Kept in a header so tools/module24test can
// check it against DroppedItems' matrix without linking the game hooks.
namespace itembox {

struct Aabb {
    float x0, y0, z0, x1, y1, z1;
};

inline Aabb follow(const Aabb& real, float halfW, float height, float halfD, const renderhooks::ItemBoxHint& hint) {
    const float rad = 0.0174532925f;
    const float c = std::fabs(std::cos(hint.tiltDeg * rad));
    const float s = std::fabs(std::sin(hint.tiltDeg * rad));
    const float yc = std::fabs(hint.yawCos), ys = std::fabs(hint.yawSin);
    const float hw = halfW * hint.scale, hh = height * 0.5f * hint.scale, hd = halfD * hint.scale;
    // World AABB of the box rotated by Ry(yaw) * Rx(tilt) (same order as DroppedItems::Poses::build).
    const float ex = hw * yc + hh * ys * s + hd * ys * c;
    const float ey = std::max(0.01f, hh * c + hd * s);
    const float ez = hw * ys + hh * yc * s + hd * yc * c;
    const float cx = (real.x0 + real.x1) * 0.5f;
    const float cy = (real.y0 + real.y1) * 0.5f + hint.offsetY;
    const float cz = (real.z0 + real.z1) * 0.5f;
    return {cx - ex, cy - ey, cz - ez, cx + ex, cy + ey, cz + ez};
}

} // namespace itembox
