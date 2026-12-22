#pragma once

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace sparks {

// A few square pixels that fly off something that just turned on and fall away, shared by the menu and the loader. The
// pool is fixed, so a burst never allocates.
struct Pool {
    struct Spark {
        ImVec2 at, speed;
        float life = 0.f, span = 1.f;
    };
    Spark list[40];
    unsigned seed = 0x9E3779B9u;
    int frame = -1;

    float roll() {
        seed = seed * 1664525u + 1013904223u;
        return float(seed >> 8) / float(1u << 24);
    }

    // ten sparks from somewhere in a..b, up and to the sides
    void burst(ImVec2 a, ImVec2 b, float scale) {
        int made = 0;
        for (auto& p : list) {
            if (p.life > 0.f) continue;
            float angle = -3.1415927f * (0.1f + 0.8f * roll()), speed = (50.f + 90.f * roll()) * scale;
            p.at = {a.x + (b.x - a.x) * roll(), a.y + (b.y - a.y) * (0.3f + 0.4f * roll())};
            p.speed = {std::cos(angle) * speed, std::sin(angle) * speed};
            p.span = p.life = 0.35f + 0.3f * roll();
            if (++made == 10) break;
        }
    }

    // moves and draws them in one colour; after a frame without a draw (a menu that was closed) what was still flying is dropped
    void draw(ImDrawList* d, unsigned rgb, float scale) {
        int now = ImGui::GetFrameCount();
        if (std::exchange(frame, now) != now - 1)
            for (auto& p : list) p.life = 0.f;
        float dt = ImGui::GetIO().DeltaTime, px = std::max(1.f, std::round(2.f * scale));
        for (auto& p : list) {
            if (p.life <= 0.f) continue;
            p.life -= dt;
            p.at.x += p.speed.x * dt;
            p.at.y += p.speed.y * dt;
            p.speed.y += 160.f * scale * dt;
            int alpha = int(std::clamp(p.life / p.span, 0.f, 1.f) * 255.f + 0.5f);
            ImVec2 c{std::floor(p.at.x), std::floor(p.at.y)};
            d->AddRectFilled(c, {c.x + px, c.y + px}, IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, alpha));
        }
    }
};

}
