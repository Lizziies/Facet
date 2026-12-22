#pragma once

#include <cstdint>

// Single LevelRendererPlayer::getFov and camera adapter shared by FOV Changer, Smooth FOV, Zoom, View Model,
// Bow Sensitivity and FreeLook.
namespace camera {

void init();
bool fovHooked();
bool turnDeltaHooked();
bool turnDeltaObserved();
bool freeLookReady();
void checkFreeLook();

// FOV Changer: override base world FOV (degrees) and optionally ignore dynamic sprint/potion/water shifts.
struct FovOverride {
    bool enabled = false;
    float baseFov = 90.f;
    bool keepDynamic = true;
};
void setFovOverride(const FovOverride& cfg);

// View Model optional hand/item FOV (passes where world == false; vanilla is 70).
void setItemFov(bool enabled, float fov);

// Smooth FOV: easing filter applied after base override and before Zoom.
struct SmoothCfg {
    bool enabled = false;
    int smoothMs = 90;
    bool turning = false;
    int degrees = 2;
};
void setSmoothFov(const SmoothCfg& cfg);
// Minimal View Bobbing: keeps the FOV at the option's value while sprinting, with speed or drawing a bow
void setSteadyFov(bool on);
void resetSmoothFov();

// Zoom: target FOV multiplier or absolute zoom FOV, smoothed at frame rate.
struct ZoomState {
    bool active = false;
    float targetFov = 30.f;
    bool smooth = true;
    int smoothMs = 80;
};
void setZoom(const ZoomState& cfg);
float currentZoomRatio();

// Bow Sensitivity indicator for selftest logging inside LocalPlayer::applyTurnDelta.
bool bowUsesTurn();
bool bowMotionSeen();
void reportBowMotion(const char* channel = "applyTurnDelta");
// Marks that the raw input or GameInput path scaled a non-zero mouse delta this frame.
void noteDeviceScale();
void setBowScaling(bool active);

// FreeLook: the game turns the camera with the mouse while the player keeps its rotation, so the server sees no turn.
// sensitivity scales the mouse while looking around (1 is the game's own); viewMode 0 is third person back, 1 front.
void setFreeLook(bool active, bool invertX, bool invertY, float sensitivity, int viewMode = 0);
bool freeLooking();
// the mouse factor per axis while FreeLook looks around; false while the mouse passes untouched
bool freeLookScale(float& x, float& y);

// Latest LevelRendererPlayer pointer and camera origin captured from world rendering.
uintptr_t levelRendererPlayer();
bool origin(float (&out)[3]);

}
