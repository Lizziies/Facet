#pragma once

#include <windows.h>

namespace stalls {

// every Present on the game's swapchain, on the render thread
void frame(HWND window);
// Facet's background thread, every few milliseconds: when the game has not presented for a while, it notes where the
// game and render threads are and whether they are computing or waiting
void watch();
void close();

}
