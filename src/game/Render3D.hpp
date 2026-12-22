#pragma once

#include <cstdint>

// Native depth-tested 3D renderer running inside Minecraft's world pass using Minecraft's own Tessellator,
// mSelectionBoxMaterial (depth test enabled) and MeshHelpers::renderMeshImmediately.
// Powers both visual F3+B Hitboxes (never wallhack/ESP) and custom Block Outlines.
namespace render3d {

void init();
bool outlineAvailable();
bool hitboxAvailable();

struct OutlineCfg {
    bool enabled = false;
    bool hideVanilla = true;
    bool rainbow = false;
    float r = 0.95f, g = 0.55f, b = 0.70f, a = 0.9f;
    float expand = 0.002f;
    int passes = 1; // 1 = thin crisp line, 2-3 = thicker multi-pass outline
};
void setBlockOutline(const OutlineCfg& cfg);

struct HitboxCfg {
    bool enabled = false;
    bool players = true;
    bool crystals = true;
    bool mobs = false;
    bool items = false;
    bool followItems = true; // the box of an item Item Physics has laid down is drawn around the lying item
    bool self = false;
    bool hideInvisible = true;
    bool hurtFlash = false;
    bool eyeLine = true;
    bool lookVector = true;
    float lookLength = 2.f;
    bool rainbow = false;
    float rainbowSpeed = 1.f;
    float r = 1.f, g = 1.f, b = 1.f, a = 0.85f;
    float eyeR = 1.f, eyeG = 0.25f, eyeB = 0.35f;
    float lookR = 0.35f, lookG = 0.75f, lookB = 1.f;
    float hurtR = 1.f, hurtG = 0.25f, hurtB = 0.35f;
    float maxDistance = 64.f;
};
void setHitbox(const HitboxCfg& cfg);

}
