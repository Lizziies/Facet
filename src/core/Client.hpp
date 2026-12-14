#pragma once

#include "Video.hpp"

#include <windows.h>

#include <optional>

namespace client {

bool start(HMODULE self);
void requestUnload();
bool unloadWaiting();
bool unloading();
HMODULE module();

// the player's VSync choice from video.ini, nullopt while there is none
std::optional<video::Choice> videoChoice();
// what options.txt said when Facet started, for the switches before the game's own options can be read
std::optional<video::Choice> gameVideo();
// saves it to video.ini and applies it to the running game at once
void chooseVideo(video::Choice c);

}
