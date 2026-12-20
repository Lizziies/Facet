#pragma once

#include <cstdint>

// Minecraft's own options, read and changed while the game runs: its VSync and improved input response, both
// BoolOptions. The game only uses improved input response while its own VSync is on.
namespace gameopts {

void init();
void shutdown();
// the client a HUD renderer was handed; options are looked up through it on the next player tick
void seeClient(uintptr_t client);
// what video.ini asks for; set on the next player tick when the game holds something else, VSync first
void want(bool gameVsync, bool inputResponse);
// no wish: the options stay as the game and the main client set them
void leave();

// Live vanilla FOV option value (30..120), or -1 while unread
float fovValue();

// Live perspective option (0 first-person, 1 third-person back, 2 third-person front) for FreeLook & Nametag
bool thirdPersonAvailable();
int thirdPerson();
int effectivePerspective();
void wantThirdPerson(int mode);
void setPerspectiveOverride(int mode); // -1 restores vanilla perspective immediately
// Snaplook's perspective, used while FreeLook sets none; -1 lets it go
void setSnapPerspective(int mode);
// true once Options::getPlayerViewPerspective is hooked, so an override takes effect in the next frame
bool perspectiveOverridable();

// Live gamma option (Fullbright and Dynamic Lighting share it cleanly and restore the original value)
// fadeMs: 0 = instant switch, >0 = smooth gamma ramp in milliseconds.
bool gammaAvailable();
void setFullbright(bool on, float gamma, float fadeMs = 0.f);
void setDynamicLight(bool on, float boost);

// Live screen & game-tip animation BoolOptions (for Faster Inventory, strictly client-side)
bool screenAnimAvailable();
void wantScreenAnimations(bool on);
void leaveScreenAnimations();
bool gameTipsAnimAvailable();
void wantGameTipsAnimation(bool on);
void leaveGameTipsAnimation();

struct AnimStatus {
    bool screenAvail = false;
    int screenOrig = -1; // -1 unread, 0 was already off in Minecraft, 1 was on
    int screenNow = -1;
    bool tipsAvail = false;
    int tipsOrig = -1;
    int tipsNow = -1;
};
AnimStatus screenAnimStatus();

struct State {
    // the options as the game holds them: 0, 1, or -1 while unknown
    int option = -1;
    int vsync = -1;
    // the service the game builds for it is registered
    bool running = false;
};
State inputResponse();
bool available();

}
