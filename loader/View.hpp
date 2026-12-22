#pragma once

#include "core/MainClient.hpp"
#include "core/Scheme.hpp"

#include <windows.h>

#include <string>

namespace view {

struct Settings {
    bool autoInject = true;
    bool closeAfter = false;
    bool vsync = true;
    bool inputResponse = true;
    mainclient::Choice client;
    // the accent and the animations, shared with the Look page of the menu in the game
    scheme::Choice look;
    // betas update like releases; otherwise a new beta is offered once per version
    bool beta = false;
    std::string betaDeclined;
    // the anonymous usage count; off deletes the random id it sends
    bool count = true;
};

void loadFonts();
void setScale(float scale);
void setPicture(void* view, int width, int height);
float titleHeight();
float closeZone();
bool hitsControl(float x, float y);
int baseWidth();
int baseHeight();

// draws one frame; returns false once the window should close
bool frame(HWND window, Settings& settings);
bool closeDue();
// notices a finished injection, also while the window is minimized and no frame is drawn
void tick(const Settings& settings);

}
