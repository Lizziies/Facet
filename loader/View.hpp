#pragma once

#include <windows.h>

namespace view {

struct Settings {
    bool autoInject = true;
    bool closeAfter = false;
    bool vsync = true;
    bool inputResponse = true;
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
