#pragma once

#include "ItemBoxMath.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

// The pose of every dropped item in view, for Item Physics. Nothing here allocates and nothing scans the table, so an
// item costs the same with one on the floor or three hundred.
namespace dropped {

// what the game knows about one item this frame
struct Sight {
    bool onGround = false;
    bool hasHeight = false;
    float height = 0.f;
};

class Poses {
public:
    // The item's pose, worked out once per item and frame however often the game draws it. `look` fills a Sight; `dt`
    // is the time since the last frame.
    template <class Look>
    Pose& step(uint32_t id, uint32_t frame, float dt, float spin, Look&& look, const Style& style = {}) {
        Item& it = slot(id, frame);
        if (it.used && it.id == id && it.frame == frame) return it.pose;

        Sight s;
        look(s);
        const bool fresh = !it.used || it.id != id;
        const float restAngle = std::clamp(style.tiltDeg, 0.f, 90.f);
        if (fresh) {
            it = {};
            it.used = true;
            it.id = id;
            it.pose.angleDeg = s.onGround ? restAngle : 0.f;
            it.pose.settle = s.onGround ? 1.f : 0.f;
            it.height = s.height;
            const float yaw = float((id * 2654435761u) % 360u) * rad;
            it.yawCos = std::cos(yaw);
            it.yawSin = std::sin(yaw);
        }
        it.frame = frame;
        it.drawn = false;
        dt = std::clamp(dt, 0.f, 0.05f);

        // Some items rest without the ground flag (in water, on a slab edge). Time, not frames: at the top of a throw
        // an item hardly moves for a few frames too.
        if (s.hasHeight) {
            it.still = !fresh && std::fabs(s.height - it.height) < 0.0015f ? std::min(it.still + dt, 1.f) : 0.f;
            it.height = s.height;
        }

        Pose& p = it.pose;
        if (s.onGround || it.still >= 0.12f) {
            const float goal = restAngle >= 89.f && p.angleDeg >= 180.f ? 270.f : restAngle;
            p.angleDeg += (goal - p.angleDeg) * (1.f - std::exp(-16.f * dt));
            if (std::fabs(goal - p.angleDeg) < 0.1f) p.angleDeg = goal;
            p.settle = std::min(1.f, p.settle + dt * 12.f);
        } else {
            p.angleDeg = std::fmod(p.angleDeg + 380.f * spin * dt, 360.f);
            p.settle = std::max(0.f, p.settle - dt * 10.f);
        }
        const float yc = style.randomYaw ? it.yawCos : 1.f, ys = style.randomYaw ? it.yawSin : 0.f;
        const float c = std::cos(p.angleDeg * rad), sn = std::sin(p.angleDeg * rad);
        const float turn[9] = {yc, 0.f, -ys, ys * sn, c, yc * sn, ys * c, -sn, yc * c};
        std::memcpy(p.turn, turn, sizeof(turn));
        return p;
    }

    // what the item was drawn as this frame, so its box can be drawn round it
    void drew(uint32_t id, uint32_t frame, float unit, const float (&off)[3]) {
        Item& it = slot(id, frame);
        if (!it.used || it.id != id || it.frame != frame || !it.pose.mesh) return;
        for (int i = 0; i < 3; i++) { // along the item's own edges, so the box fits closely round all copies
            const float* edge = it.pose.turn + i * 3;
            const float at = edge[0] * off[0] + edge[1] * off[1] + edge[2] * off[2];
            it.lo[i] = it.drawn ? std::min(it.lo[i], at) : at;
            it.hi[i] = it.drawn ? std::max(it.hi[i], at) : at;
        }
        it.unit = unit;
        it.drawn = true;
    }

    // Where the item lies, without touching its slot, so a module that only draws a box never changes what the item
    // renderer does. The previous frame counts too: the box may be drawn before the item of this frame is.
    bool placed(uint32_t id, uint32_t frame, const Style& style, Placed& out) const {
        const size_t home = (id * 2654435761u) >> 23;
        for (size_t i = 0; i < probes; i++) {
            const Item& it = items[(home + i) % slots];
            if (!it.used || it.id != id) continue;
            if (frame - it.frame > 1 || !it.drawn) return false;
            const float k = unitOf(style, it.unit);
            out = {};
            out.offset[1] = rise(it.pose, *it.pose.mesh, style, k);
            for (int e = 0; e < 3; e++) {
                const float middle = (it.lo[e] + it.hi[e]) * 0.5f;
                out.half[e] = it.pose.mesh->half[e] * k + (it.hi[e] - it.lo[e]) * 0.5f;
                for (int r = 0; r < 3; r++) out.offset[r] += it.pose.turn[e * 3 + r] * middle;
            }
            std::memcpy(out.turn, it.pose.turn, sizeof(out.turn));
            return true;
        }
        return false;
    }

private:
    static constexpr float rad = 0.0174532925f;
    static constexpr size_t slots = 512;
    static constexpr size_t probes = 8;

    struct Item {
        bool used = false;
        uint32_t id = 0;
        uint32_t frame = 0;
        float height = 0.f, still = 0.f;
        float yawCos = 1.f, yawSin = 0.f;
        Pose pose;
        float unit = 0.f;
        bool drawn = false;
        float lo[3]{}, hi[3]{}; // the copies' middles
    };

    // the item's own slot, else a free one, else the one not drawn for longest
    Item& slot(uint32_t id, uint32_t frame) {
        const size_t home = (id * 2654435761u) >> 23;
        Item* pick = nullptr;
        for (size_t i = 0; i < probes; i++) {
            Item& it = items[(home + i) % slots];
            if (it.used && it.id == id) return it;
            if (pick && !pick->used) continue;
            if (!pick || !it.used || frame - it.frame > frame - pick->frame) pick = &it;
        }
        return *pick;
    }

    std::array<Item, slots> items{};
};

}
