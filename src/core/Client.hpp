#pragma once

#include "MainClient.hpp"
#include "Scheme.hpp"
#include "Video.hpp"

#include <windows.h>

#include <optional>

namespace client {

bool start(HMODULE self);
void requestUnload();
bool unloadWaiting();
bool unloading();
HMODULE module();

// the main client from client.ini; none while there is no file
mainclient::Choice mainChoice();
// Facet sets VSync, input response and the field of view: without a main client, or with Facet's own chosen
bool facetFeel();
// the player's VSync choice from video.ini, nullopt while there is none
std::optional<video::Choice> videoChoice();
// what options.txt said when Facet started, for the switches before the game's own options can be read
std::optional<video::Choice> gameVideo();
// saves it to video.ini and applies it to the running game at once
void chooseVideo(video::Choice c);
// the accent and the animations from look.ini, shared with the loader; the defaults while there is none
scheme::Choice schemeChoice();
// saves it to look.ini, so the loader follows, and uses it from the next frame on
void chooseScheme(scheme::Choice c);

}
