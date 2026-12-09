#include "Image.hpp"

#include <miniz.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_TGA
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_MAX_DIMENSIONS 8192
#include <stb_image.h>

#include <algorithm>
#include <cstring>

namespace img {

// enough for an animated texture strip, far below what a decompression bomb asks for
constexpr size_t maxPixels = 1024 * 1024;

std::optional<Image> decode(std::span<const uint8_t> bytes) {
    if (bytes.empty() || bytes.size() > 0x7fffffff) return std::nullopt;
    int w = 0, h = 0, channels = 0;
    // a few hundred KB of PNG can inflate to 8192x8192, a quarter GB on the render thread
    if (!stbi_info_from_memory(bytes.data(), int(bytes.size()), &w, &h, &channels) || size_t(w) * size_t(h) > maxPixels) return std::nullopt;
    stbi_uc* data = stbi_load_from_memory(bytes.data(), int(bytes.size()), &w, &h, &channels, 4);
    if (!data) return std::nullopt;
    Image out{w, h, std::vector<uint8_t>(data, data + size_t(w) * size_t(h) * 4)};
    stbi_image_free(data);
    return out;
}

std::string encodePng(const Image& image) {
    if (image.width <= 0 || image.height <= 0 ||
        image.rgba.size() < size_t(image.width) * size_t(image.height) * 4)
        return {};
    size_t len = 0;
    void* png = tdefl_write_image_to_png_file_in_memory_ex(image.rgba.data(), image.width, image.height, 4, &len, 6, MZ_FALSE);
    if (!png) return {};
    std::string out(static_cast<const char*>(png), len);
    mz_free(png);
    return out;
}

Image fit(const Image& image, int side) {
    if (side <= 0 || image.width <= 0 || image.height <= 0 ||
        image.rgba.size() < size_t(image.width) * size_t(image.height) * 4)
        return {};
    if (image.width <= side && image.height <= side) return image;
    float k = float(side) / float(std::max(image.width, image.height));
    int w = std::max(1, int(float(image.width) * k)), h = std::max(1, int(float(image.height) * k));
    Image out{w, h, std::vector<uint8_t>(size_t(w) * size_t(h) * 4)};
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int sx = x * image.width / w, sy = y * image.height / h;
            std::memcpy(&out.rgba[(size_t(y) * size_t(w) + size_t(x)) * 4], &image.rgba[(size_t(sy) * size_t(image.width) + size_t(sx)) * 4], 4);
        }
    return out;
}

}
