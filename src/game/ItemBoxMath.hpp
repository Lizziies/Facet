#pragma once

#include <algorithm>
#include <cmath>

// Where Item Physics puts a dropped item and the box Hitbox draws round it. Nothing but math, so tools/hitboxtest can
// hold it against the game's own matrices.
namespace dropped {

// What the game draws for an item, in the space renderItem is entered with (docs/research.md, "Dropped items"): an icon
// stands on the origin instead of being centred on it, a block that is drawn as an icon sits lower, a block is a cube.
struct Mesh {
    float centre[3];
    float half[3];
};
inline constexpr Mesh icon{{0.f, 0.75f, -0.046875f}, {0.75f, 0.75f, 0.046875f}};
inline constexpr Mesh blockIcon{{0.f, 0.28125f, -0.046875f}, {0.75f, 0.75f, 0.046875f}};
inline constexpr Mesh cube{{0.f, 0.f, 0.f}, {0.5f, 0.5f, 0.5f}};

// an item's position is the middle of its box, which is 0.25 high
inline constexpr float aboveGround = 0.125f;

struct Style {
    float tiltDeg = 90.f;    // 0 upright .. 90 flat
    float lift = 0.f;        // blocks above the ground, below 0 into it
    float scale = 1.f;       // 0.6 .. 1.5
    bool randomYaw = true;   // deterministic unique yaw per item vs grid-aligned
};

struct Pose {
    float angleDeg = 0.f; // 0 upright, 90 flat on the ground
    float settle = 0.f;   // 0 still falling, 1 fully on the ground
    float turn[9]{};      // rotateY(yaw) * rotateX(angle), column major
    const Mesh* mesh = nullptr; // what the game draws for this item, once somebody has asked
};

// the box round everything drawn for an item, from the item's position
struct Placed {
    float offset[3]{};
    float half[3]{};
    float turn[9]{};
};

inline float unitOf(const Style& st, float unit) { return unit * std::clamp(st.scale, 0.5f, 1.8f); }

// How far the middle of the item moves up or down from the item's position: not at all while it falls, onto the ground
// once it landed, whatever angle and size it has.
inline float rise(const Pose& p, const Mesh& mesh, const Style& st, float k) {
    const float reach = (mesh.half[1] * std::fabs(p.turn[4]) + mesh.half[2] * std::fabs(p.turn[7])) * k;
    return p.settle * (reach - aboveGround + st.lift);
}

inline bool isCube(const Mesh& mesh) { return mesh.half[2] == mesh.half[1]; }

// Copies of an icon lie on top of each other on the side that faces up, and move into each other the more upright the
// icon is, so a tumbling pile never jumps from one side to the other. Blocks stay side by side where the game scattered
// them, a hair apart in height so that their tops don't flicker.
inline void pileUp(const Pose& p, const Mesh& mesh, float k, float copy, float (&out)[3]) {
    if (isCube(mesh)) {
        out[1] += 0.01f * copy;
        return;
    }
    for (int i = 0; i < 3; i++) out[i] += p.turn[6 + i] * p.turn[7] * 2.f * mesh.half[2] * k * copy;
}

// What the first copy is moved by for this one. `aside` is how far the game scattered it to the sides.
inline void apart(const Pose& p, const Mesh& mesh, const Style& st, float unit, const float (&aside)[2], int copy,
                  float (&out)[3]) {
    out[0] = aside[0], out[1] = 0.f, out[2] = aside[1];
    pileUp(p, mesh, unitOf(st, unit), float(copy), out);
}

// The matrix of one copy. `base` is the item's position relative to the camera, `unit` how many blocks one unit of the
// mesh is.
inline void lay(const Pose& p, const Mesh& mesh, const Style& st, float unit, const float (&base)[3],
                const float (&off)[3], float (&out)[16]) {
    const float k = unitOf(st, unit);
    const float at[3] = {base[0] + off[0], base[1] + off[1] + rise(p, mesh, st, k), base[2] + off[2]};
    for (int c = 0; c < 3; c++) {
        for (int r = 0; r < 3; r++) out[c * 4 + r] = p.turn[c * 3 + r] * k;
        out[c * 4 + 3] = 0.f;
    }
    for (int r = 0; r < 3; r++)
        out[12 + r] = at[r] - (out[r] * mesh.centre[0] + out[4 + r] * mesh.centre[1] + out[8 + r] * mesh.centre[2]);
    out[15] = 1.f;
}

}
