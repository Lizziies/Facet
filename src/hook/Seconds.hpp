#pragma once

namespace seconds {

// Facet's background thread: once a second, one line with the frames, how busy the game and render threads were,
// the clock a core reaches, CPU use of the game and the whole system, and the game's memory
void tick();
void close();

}
