#pragma once

#include <imgui.h>

// Frosted glass for the menu's panels: while the menu shows, the game's finished frame is copied with its mips ten
// times a second, a low mip is drawn under each panel as a blur, and a small mip is read back a few times a second for
// the brightness behind each panel. A closed menu copies and reads nothing.
namespace frost {

void install();
// the menu shows this frame, so the next frames get copied
void use();
// the menu is gone: the copies are let go
void rest();
// the blurred copy, at most 100 ms old, 0 when there is none
ImTextureID blurred();
// where a point of the display sits on that copy
ImVec2 uv(ImVec2 screen);
// how bright the game is behind a rect of the display, 0 to 1, from a reading a few frames old; between the mean
// and the brightest spot, so one bright line counts. -1 before the first reading.
float brightness(ImVec2 a, ImVec2 b);

}
