#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace img {

struct Image {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;
};

// PNG or TGA, the two formats texture packs use
std::optional<Image> decode(std::span<const uint8_t> bytes);
std::string encodePng(const Image& image);
// nearest neighbour, keeps pixel art sharp
Image fit(const Image& image, int maxSide);

}
