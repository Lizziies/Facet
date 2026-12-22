#pragma once

namespace gameinput {

// The game reads keyboard and mouse through GameInput, which window messages don't cover. While the menu is
// open its readings come back empty, so nothing reaches the game behind the menu.
void tick();
bool active();
// true while the game has called the hooked GameInput keyboard getters within the last moments
bool keyPathActive();
// true while the game still sees the mouse shifted by what moved while the menu was open; unhooking then would
// turn the camera by that much
bool offset();

}
