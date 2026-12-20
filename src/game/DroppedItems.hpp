#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

// The pose of every dropped item in view, for Item Physics. Nothing here allocates and nothing scans the table, so an
// item costs the same with one on the floor or three hundred. An item that lies still keeps its finished matrix.
namespace dropped {

// what the game knows about one item this frame; the height is only asked for while it is not on the ground
struct Sight {
    bool onGround = false;
    bool hasHeight = false;
    float height = 0.f;
};

struct Style {
    float tiltDeg = 90.f;    // 0 upright .. 90 flat
    float groundY = -0.14f;  // -0.25 .. +0.10
    float scale = 1.f;       // 0.6 .. 1.5
    bool randomYaw = true;   // deterministic unique yaw per item vs grid-aligned
    uint32_t gen = 0;        // bumps when settings change so resting matrices rebuild once
};

// Read-only view of the pose the hitbox debugger needs to follow a lying item.
struct PoseInfo {
    float angleDeg = 0.f;   // current tilt: 0 upright, 90 flat on the ground
    float settle = 0.f;     // 0 still falling, 1 fully on the ground
    float yawCos = 1.f, yawSin = 0.f;
};

class Poses {
public:
    // The item's own matrix (column major, goes after the game's), worked out once per item and frame however often
    // the game draws it. `look` fills a Sight; `dt` is the time since the last frame.
    template <class Look>
    const float* step(uint32_t id, uint32_t frame, float dt, float spin, Look&& look, const Style& style = {}) {
        Item& it = slot(id, frame);
        if (it.used && it.id == id && it.frame == frame && it.styleGen == style.gen) return it.local;

        Sight s;
        look(s);
        const bool fresh = !it.used || it.id != id;
        const bool styleChanged = !fresh && it.styleGen != style.gen;
        const float restAngle = std::clamp(style.tiltDeg, 0.f, 90.f);
        if (fresh) {
            it = {};
            it.used = true;
            it.id = id;
            it.angle = s.onGround ? restAngle : 0.f;
            it.settle = s.onGround ? 1.f : 0.f;
            it.height = s.height;
            const float yaw = float((id * 2654435761u) % 360u) * rad;
            it.yawCos = std::cos(yaw);
            it.yawSin = std::sin(yaw);
        }
        it.frame = frame;
        it.styleGen = style.gen;
        dt = std::clamp(dt, 0.f, 0.05f);

        // Some items rest without the ground flag (in water, on a slab edge). Time, not frames: at the top of a throw
        // an item hardly moves for a few frames too.
        if (s.hasHeight) {
            it.still = !fresh && std::fabs(s.height - it.height) < 0.0015f ? std::min(it.still + dt, 1.f) : 0.f;
            it.height = s.height;
        }
        const bool grounded = s.onGround || it.still >= 0.12f;

        if (grounded) {
            const float goal = (restAngle >= 89.f && it.angle >= 180.f) ? 270.f : restAngle;
            if (it.angle == goal && it.settle == 1.f && !fresh && !styleChanged) return it.local;
            if (styleChanged && it.settle >= 0.99f) {
                it.angle = goal;
                it.settle = 1.f;
            } else {
                it.angle += (goal - it.angle) * (1.f - std::exp(-16.f * dt));
                if (std::fabs(goal - it.angle) < 0.1f) it.angle = goal;
                it.settle = std::min(1.f, it.settle + dt * 12.f);
            }
        } else {
            it.angle = std::fmod(it.angle + 380.f * spin * dt, 360.f);
            it.settle = std::max(0.f, it.settle - dt * 10.f);
        }
        build(it, style);
        return it.local;
    }

    // Read-only pose lookup for the hitbox overlay: no slot is created or touched, so a module that only draws a
    // box never changes what the item renderer does. Accepts the previous frame too (the box is drawn before the
    // item for that frame is posed).
    bool poseOf(uint32_t id, uint32_t frame, PoseInfo& out) const {
        const size_t home = (id * 2654435761u) >> 23;
        for (size_t i = 0; i < probes; i++) {
            const Item& it = items[(home + i) % slots];
            if (!it.used || it.id != id) continue;
            if (it.frame != frame && frame - it.frame > 1) return false;
            out.angleDeg = it.angle;
            out.settle = it.settle;
            out.yawCos = it.yawCos;
            out.yawSin = it.yawSin;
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
        uint32_t styleGen = 0;
        float angle = 0.f, settle = 0.f, height = 0.f, still = 0.f;
        float yawCos = 1.f, yawSin = 0.f;
        float local[16]{};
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

    // translate(0, groundY * settle, 0) * rotateY(yaw) * rotateX(angle) * scale(sc)
    static void build(Item& it, const Style& st) {
        const float yc = st.randomYaw ? it.yawCos : 1.f;
        const float ys = st.randomYaw ? it.yawSin : 0.f;
        const float sc = std::clamp(st.scale, 0.5f, 1.8f);
        const float c = std::cos(it.angle * rad), s = std::sin(it.angle * rad);
        const float m[16] = {yc * sc,      0.f,               -ys * sc,    0.f,
                             ys * s * sc,  c * sc,            yc * s * sc, 0.f,
                             ys * c * sc,  -s * sc,           yc * c * sc, 0.f,
                             0.f,          st.groundY * it.settle, 0.f,    1.f};
        std::memcpy(it.local, m, sizeof(m));
    }

    std::array<Item, slots> items{};
};

}
