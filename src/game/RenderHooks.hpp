#pragma once

#include <cstdint>

// Centralized verified game rendering hooks for Hurt Color, Glint Color, Fire Height, Nametag,
// View Model, Block Hit and Item Physics.
// Each feature validates its own signatures and offsets independently so an update only greys out what changed.
namespace renderhooks {

void init();
void shutdown();

// Hurt Color: intercepts GPU OverlayColor uniforms in UniformBuffer::set and ActorShader::submitBatched.
// target: 0 = All entities, 1 = Enemies only, 2 = Only me.
struct HurtColorCfg {
    bool enabled = false;
    bool rainbow = false;
    float r = 0.973f, g = 0.314f, b = 0.973f, a = 0.8f; // matches Princess Hit Color pack
    int target = 0;
};
bool hurtColorAvailable();
void setHurtColor(const HurtColorCfg& cfg);

// Glint Color: intercepts GPU GlintColor uniform in UniformBuffer::set (armor, held/dropped items, hotbar, inventory).
struct GlintCfg {
    bool enabled = false;
    bool rainbow = false;
    float r = 0.95f, g = 0.55f, b = 0.70f, a = 1.0f;
    float strength = 1.0f;
    float rainbowSpeed = 1.0f;
    bool pulse = false;
    float pulseSpeed = 1.0f;
};
bool glintAvailable();
void setGlintColor(const GlintCfg& cfg);

// Fire Height: hides, shifts, scales or tints the verified first-person minecraft:fire overlay inside
// LevelRendererPlayer::renderBlockOverlays -> drawBlockOverlayMesh (never touches pumpkin, spyglass, portal or snow).
struct FireCfg {
    bool enabled = false;
    bool hide = false;
    float offsetY = -0.35f; // -0.7..0.2
    float scale = 0.75f;    // 0.2..1.2
    float opacity = 0.90f;  // 0.15..1.0
    bool customColor = false;
    float r = 1.f, g = 1.f, b = 1.f;
};
bool fireAvailable();
bool fireDrawRecent();
void setFireHeight(const FireCfg& cfg);

// View Model & Block Hit: transforms held item matrix inside ItemInHandRenderer::renderItem.
struct ViewModelCfg {
    bool enabled = false;
    float x = 0.f, y = 0.f, z = 0.f;
    float scale = 1.f;
    float rotX = 0.f, rotY = 0.f, rotZ = 0.f;
    bool affectOffhand = false;
    bool third = false;
    float thirdX = 0.f, thirdY = 0.f, thirdZ = 0.f, thirdScale = 1.f;
    float thirdPitch = 0.f, thirdYaw = 0.f, thirdRoll = 0.f;
};
struct BlockHitCfg {
    bool enabled = false;
    float swingBoost = 1.f;
    int transitionMs = 120;
    bool third = true;
    float height = 0.f;
    bool hideCrosshair = false;
};
bool viewModelAvailable();
void setViewModel(const ViewModelCfg& cfg);
void setBlockHit(const BlockHitCfg& cfg);

// True while Block Hit hides the crosshair (block pose held or still fading out, 120 ms grace).
// Read by both the vanilla HudCursorRenderer hook and the custom Crosshair module.
bool blockHitHidesCrosshair();

// Nametag: hooks BaseActorRenderer::renderNameTag, NameTagRenderObject::build, and reversible third-person own-nametag display.
struct NametagCfg {
    bool enabled = false;
    bool hide = false;
    bool showOwn = true;
    float bgOpacity = 0.25f;
    bool customBg = false;
    float bgR = 0.05f, bgG = 0.05f, bgB = 0.07f;
    bool customText = false;
    float textR = 1.f, textG = 1.f, textB = 1.f;
    float scale = 1.f;
};
bool nametagAvailable();
void setNametag(const NametagCfg& cfg);
void syncNametagPerspective(int perspective);

// Item Physics: lays dropped items flat on the ground via ItemInHandRenderer::renderItem + ItemRenderer::renderItemGroup.
bool itemPhysicsAvailable();
void setItemPhysics(bool enabled, float spinSpeed, float tiltDeg = 90.f, float groundY = -0.14f, float scale = 1.f,
                    bool randomYaw = true);

// Debug hitbox follow: the pose Item Physics currently draws a dropped item with, so the hitbox overlay can sit
// exactly on the lying item. Only true while Item Physics is on and the item has a pose this frame.
struct ItemBoxHint {
    float offsetY = 0.f;  // shift applied to the item, mostly sinking onto the ground
    float tiltDeg = 90.f; // 0 upright .. 90 flat
    float scale = 1.f;
    float yawCos = 1.f, yawSin = 0.f; // yaw the item is turned by
};
bool itemPhysicsHint(uint32_t entityId, ItemBoxHint& out);

}
