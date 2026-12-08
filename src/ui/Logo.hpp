#pragma once

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace logo {

// normalized proportions (cap height = 1.0) shared by the loader, in-game menu and welcome card
constexpr float stroke = 0.165f;
constexpr float wF = 0.64f, wA = 0.90f, wC = 0.80f, wE = 0.64f, wT = 0.74f;
constexpr float gFA = 0.24f, gAC = 0.26f, gCE = 0.30f, gET = 0.26f;
constexpr float aspect = wF + gFA + wA + gAC + wC + gCE + wE + gET + wT;

inline float width(float height) { return height * aspect; }

inline ImU32 color(unsigned hex, float alpha) {
    int a = int(std::clamp(alpha, 0.f, 1.f) * 255.f + 0.5f);
    return IM_COL32((hex >> 16) & 0xFF, (hex >> 8) & 0xFF, hex & 0xFF, a);
}

inline void drawPass(ImDrawList* d, ImVec2 origin, float h, float alpha, bool monochrome, ImU32 monoCol) {
    ImU32 white = monochrome ? monoCol : color(0xF2EFF5, alpha);
    auto rect = [&](float x0, float y0, float x1, float y1, ImU32 c) {
        d->AddRectFilled({origin.x + x0 * h, origin.y + y0 * h}, {origin.x + x1 * h, origin.y + y1 * h}, c);
    };

    float x = 0.f;

    // F
    rect(x, 0.f, x + stroke, 1.f, white);
    rect(x, 0.f, x + wF, stroke, white);
    rect(x, 0.42f, x + 0.52f, 0.42f + stroke, white);
    x += wF + gFA;

    // A: four-plane faceted pink crystal
    auto pt = [&](float px, float py) -> ImVec2 { return {origin.x + (x + px) * h, origin.y + py * h}; };
    ImVec2 top = pt(0.45f, -0.04f);
    ImVec2 bl = pt(0.00f, 1.00f), bli = pt(0.24f, 1.00f);
    ImVec2 mid = pt(0.45f, 0.46f);
    ImVec2 bri = pt(0.66f, 1.00f), br = pt(0.90f, 1.00f);
    if (monochrome) {
        d->AddQuadFilled(top, mid, bli, bl, monoCol);
        d->AddQuadFilled(top, br, bri, mid, monoCol);
    } else {
        d->AddQuadFilled(top, mid, bli, bl, color(0xF5A5C6, alpha));
        d->AddQuadFilled(top, pt(0.36f, 0.38f), pt(0.11f, 1.00f), bl, color(0xFFD2E4, alpha));
        d->AddQuadFilled(top, br, bri, mid, color(0xC45A88, alpha));
        d->AddQuadFilled(top, br, pt(0.79f, 1.00f), pt(0.54f, 0.38f), color(0x9C3C68, alpha));
    }
    x += wA + gAC;

    // C: geometric elliptical ribbon
    constexpr int segs = 28;
    constexpr float pi = 3.14159265f;
    float rx = 0.46f * h, ry = 0.52f * h;
    float irx = (0.46f - stroke) * h, iry = (0.52f - stroke) * h;
    float cx = origin.x + (x + 0.46f) * h, cy = origin.y + 0.50f * h;
    float a0 = 44.f * pi / 180.f, a1 = 316.f * pi / 180.f;
    for (int i = 0; i < segs; i++) {
        float t0 = a0 + (a1 - a0) * (float(i) / float(segs));
        float t1 = a0 + (a1 - a0) * (float(i + 1) / float(segs));
        float c0 = std::cos(t0), s0 = std::sin(t0), c1 = std::cos(t1), s1 = std::sin(t1);
        d->AddQuadFilled({cx + rx * c0, cy + ry * s0}, {cx + rx * c1, cy + ry * s1},
                         {cx + irx * c1, cy + iry * s1}, {cx + irx * c0, cy + iry * s0}, white);
    }
    x += wC + gCE;

    // E
    rect(x, 0.f, x + stroke, 1.f, white);
    rect(x, 0.f, x + wE, stroke, white);
    rect(x, 0.42f, x + 0.52f, 0.42f + stroke, white);
    rect(x, 1.f - stroke, x + wE, 1.f, white);
    x += wE + gET;

    // T
    rect(x, 0.f, x + wT, stroke, white);
    rect(x + (wT - stroke) * 0.5f, 0.f, x + (wT + stroke) * 0.5f, 1.f, white);
}

inline void draw(ImDrawList* d, ImVec2 pos, float height, float alpha = 1.f, bool shadow = true) {
    if (alpha <= 0.f || height <= 0.f) return;
    if (shadow) {
        float s1 = std::max(1.f, height * 0.045f);
        float s2 = std::max(1.5f, height * 0.085f);
        ImU32 wide = color(0x0A070D, alpha * 0.22f);
        ImU32 close = color(0x0A070D, alpha * 0.48f);
        drawPass(d, {pos.x - s1, pos.y + s2}, height, alpha, true, wide);
        drawPass(d, {pos.x + s1, pos.y + s2}, height, alpha, true, wide);
        drawPass(d, {pos.x, pos.y + s1}, height, alpha, true, close);
    }
    drawPass(d, pos, height, alpha, false, 0);
}

}
