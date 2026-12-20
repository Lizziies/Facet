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

// the A on its own, a faceted pink crystal 0.9 times as wide as it is tall; Facet's mark on toasts and the module list
inline void crystal(ImDrawList* d, ImVec2 origin, float h, float alpha, bool monochrome = false, ImU32 monoCol = 0) {
    auto pt = [&](float px, float py) -> ImVec2 { return {origin.x + px * h, origin.y + py * h}; };
    ImVec2 top = pt(0.45f, -0.04f);
    ImVec2 bl = pt(0.00f, 1.00f), bli = pt(0.24f, 1.00f);
    ImVec2 mid = pt(0.45f, 0.46f);
    ImVec2 bri = pt(0.66f, 1.00f), br = pt(0.90f, 1.00f);
    if (monochrome) {
        d->AddQuadFilled(top, mid, bli, bl, monoCol);
        d->AddQuadFilled(top, br, bri, mid, monoCol);
        return;
    }
    ImVec2 lRidge = pt(0.36f, 0.38f), lBase = pt(0.11f, 1.00f);
    ImVec2 rRidge = pt(0.54f, 0.38f), rBase = pt(0.79f, 1.00f);
    ImU32 leftInner = color(0xF5A5C6, alpha);
    ImU32 leftOuter = color(0xFFD2E4, alpha);
    ImU32 rightInner = color(0xC45A88, alpha);
    ImU32 rightOuter = color(0x9C3C68, alpha);
    d->AddQuadFilled(top, lRidge, lBase, bl, leftOuter);
    d->AddTriangleFilled(top, mid, lRidge, leftInner);
    d->AddQuadFilled(lRidge, mid, bli, lBase, leftInner);
    d->AddQuadFilled(top, br, rBase, rRidge, rightOuter);
    d->AddTriangleFilled(top, rRidge, mid, rightInner);
    d->AddQuadFilled(rRidge, rBase, bri, mid, rightInner);
}

inline void drawPass(ImDrawList* d, ImVec2 origin, float h, float alpha, bool monochrome, ImU32 monoCol) {
    ImU32 white = monochrome ? monoCol : color(0xF2EFF5, alpha);
    auto rect = [&](float x0, float y0, float x1, float y1, ImU32 c) {
        d->AddRectFilled({origin.x + x0 * h, origin.y + y0 * h}, {origin.x + x1 * h, origin.y + y1 * h}, c);
    };

    float x = 0.f;

    // F (disjoint bars so semi-transparent fades have no dark corner overlap seams)
    rect(x, 0.f, x + stroke, 1.f, white);
    rect(x + stroke, 0.f, x + wF, stroke, white);
    rect(x + stroke, 0.42f, x + 0.52f, 0.42f + stroke, white);
    x += wF + gFA;

    // A: four-plane faceted pink crystal (disjoint facets)
    crystal(d, {origin.x + x * h, origin.y}, h, alpha, monochrome, monoCol);
    x += wA + gAC;

    // C: one stroked arc, so no antialiased seams show between segments
    constexpr float pi = 3.14159265f;
    float cx = origin.x + (x + 0.46f) * h, cy = origin.y + 0.50f * h;
    d->PathEllipticalArcTo({cx, cy}, {(0.46f - stroke * 0.5f) * h, (0.52f - stroke * 0.5f) * h}, 0.f,
                           44.f * pi / 180.f, 316.f * pi / 180.f, 32);
    d->PathStroke(white, stroke * h);
    x += wC + gCE;

    // E (disjoint bars)
    rect(x, 0.f, x + stroke, 1.f, white);
    rect(x + stroke, 0.f, x + wE, stroke, white);
    rect(x + stroke, 0.42f, x + 0.52f, 0.42f + stroke, white);
    rect(x + stroke, 1.f - stroke, x + wE, 1.f, white);
    x += wE + gET;

    // T (disjoint bars)
    rect(x, 0.f, x + wT, stroke, white);
    rect(x + (wT - stroke) * 0.5f, stroke, x + (wT + stroke) * 0.5f, 1.f, white);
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
