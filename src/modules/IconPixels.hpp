#pragma once

#include <cstdint>
#include <vector>

// Pixel work on item icons: telling a clean copy of a slot from a broken one, and drawing a block as a cube. No
// Windows or graphics calls, so tools/icontest runs it on its own.
namespace icons::px {

struct Picture {
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
};

// spread of the outer ring of pixels; a slot on a flat background is under 10
float borderNoise(const std::vector<uint8_t>& px, int w, int h);
// clears the slot's background, reached from its edge
void keyOut(std::vector<uint8_t>& px, int w, int h);
// clears a second backdrop that runs all the way round inside the slot
void peel(std::vector<uint8_t>& px, int w, int h);
// true when the copy shows the whole item and nothing else
bool whole(const std::vector<uint8_t>& px, int w, int h);
// a block as the game's slots draw it, 32 px square
Picture cube(const Picture& top, const Picture& side);

}
