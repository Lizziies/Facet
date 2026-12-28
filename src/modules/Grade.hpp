#pragma once

#include <algorithm>
#include <array>
#include <cmath>

struct Grade {
    float saturation = 1.f, vibrance = 0.f, contrast = 1.f, brightness = 1.f, warmth = 0.f;

    std::array<float, 3> operator()(const std::array<float, 3>& c) const {
        const float luma = c[0] * 0.2126f + c[1] * 0.7152f + c[2] * 0.0722f;
        const float spread = std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]});
        const float boost = (1.f + vibrance * (1.f - std::clamp(spread, 0.f, 1.f))) * saturation;
        constexpr float warm[] = {0.14f, 0.02f, -0.18f};
        std::array<float, 3> out;
        for (size_t i = 0; i < 3; i++) {
            const float v = std::max(0.f, (luma + (c[i] - luma) * boost - 0.5f) * contrast + 0.5f);
            out[i] = std::clamp((brightness == 1.f ? v : std::pow(v, 1.f / brightness)) * (1.f + warmth * warm[i]), 0.f, 1.f);
        }
        return out;
    }
};
