#pragma once

#include <cstdint>

// Minecraft's own options, read and changed while the game runs: its VSync and improved input response, both
// BoolOptions. The game only uses improved input response while its own VSync is on.
namespace gameopts {

void init();
// the client a HUD renderer was handed; options are looked up through it on the next player tick
void seeClient(uintptr_t client);
// what video.ini asks for; set on the next player tick when the game holds something else, VSync first
void want(bool gameVsync, bool inputResponse);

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
