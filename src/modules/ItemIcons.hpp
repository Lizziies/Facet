#pragma once

#include <imgui.h>

#include <cstdint>
#include <string_view>

// Item icons exactly as the game draws them with the active texture pack. A slot the game has just drawn is copied
// out of the frame (before Facet draws over it), read back a few frames later without stalling the GPU, and kept as
// a texture for the menu. The last copy is saved in Facet's folder, so the icons are there right after a restart.
namespace icons {

constexpr int maxKinds = 16;

struct Kind {
    // name of the cache file
    const char* key;
    // texture path in the game's vanilla pack, without extension; shown until the item has been on screen
    const char* vanilla;
    // for a block: its top texture, and `vanilla` is its side; drawn as a cube like the game's slots draw blocks
    const char* top = nullptr;
};

void install(const Kind* kinds, int count);
unsigned captureMask();
// render thread, from the slot hook: where an item of this kind is on screen right now, in pixels
void seen(int kind, float x, float y, float w, float h);
// called from Facet's background thread to write newly captured icons to disk and decode dynamic vanilla icons
void flushDisk();
// the copy from the screen, else the game's own texture, else 0
ImTextureID texture(int kind);
// true once the icon came from the screen, so from the active pack
bool fromPack(int kind);
// the icon as a square, or an empty inventory slot when neither the pack nor the game folder gave one; never a
// made-up symbol
void draw(ImDrawList* d, int kind, ImVec2 a, float side, float alpha);

// Dynamic real-texture lookup for any Minecraft item id ("minecraft:diamond_chestplate", "minecraft:netherite_sword", etc.)
// Used by ArmorHUD, Durability Warning, and Inventory HUD. Lazy worker-thread decode, GPU upload on render thread.
ImTextureID byId(std::string_view itemId);
void drawById(ImDrawList* d, std::string_view itemId, ImVec2 a, float side, float alpha);

}
