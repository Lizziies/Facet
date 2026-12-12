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

}
