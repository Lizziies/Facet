#pragma once

#include <imgui.h>

#include <cstdint>

// Item icons exactly as the game draws them with the active texture pack. A slot the game has just drawn is copied
// out of the frame (before Facet draws over it), read back a few frames later without stalling the GPU, and kept as
// a texture for the menu. The last copy is saved in Facet's folder, so the icons are there right after a restart.
namespace icons {

constexpr int maxKinds = 8;

struct Kind {
    // name of the cache file
    const char* key;
    // texture path in the game's vanilla pack, without extension; shown until the item has been on screen
    const char* vanilla;
};

void install(const Kind* kinds, int count);
unsigned captureMask();
// render thread, from the slot hook: where an item of this kind is on screen right now, in pixels
void seen(int kind, float x, float y, float w, float h);
// called from Facet's background thread to write newly captured icons to disk without stalling Present
void flushDisk();
// the copy from the screen, else the game's own texture, else 0
ImTextureID texture(int kind);
// true once the icon came from the screen, so from the active pack
bool fromPack(int kind);

}
