#pragma once

#include <windows.h>

struct IDXGIAdapter3;

namespace frames {

// One call per Present on the active swapchain, on the render thread: when it started and how long Facet's own
// drawing took.
void present(LARGE_INTEGER start, double overlayMs, HWND window);
// how long the game's own Present call took, right after it returns, and the sync interval and flags it was given
void presented(double ms, UINT sync, UINT flags);
void restart();
// the adapter whose video memory budget the log follows; null lets it go
void watch(IDXGIAdapter3* adapter);
// writes the minute summary and the hitches of that minute; Facet's background thread only
void flushLog();

struct Second {
    unsigned frames = 0, slow = 0;
    double ms = 0.0, worst = 0.0, present = 0.0;
};
// the frames since the last call, for the playtest second log; Facet's background thread only
Second second();
unsigned videoMb();
// Presents seen so far on the active swapchain; any thread
unsigned count();

}
