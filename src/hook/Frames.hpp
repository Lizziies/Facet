#pragma once

#include <windows.h>

struct IDXGIAdapter3;

namespace frames {

// One call per Present on the active swapchain, on the render thread: when it started and how long Facet's own
// drawing took.
void present(LARGE_INTEGER start, double overlayMs, HWND window);
// how long the game's own Present call took, right after it returns, the sync interval the game asked for, the one
// it went out with and its flags
void presented(double ms, UINT asked, UINT sync, UINT flags);
// a GetMouseState call that brought the game a reading, on whatever thread the game reads input
void mouseRead();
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

// smoothed over the last second or so, for the menu: the share of Presents that went out without sync and that
// the game asked to sync
struct Live {
    float unsynced = 0.f, asked = 0.f;
};
Live live();

// Last completed minute, accessed on the render thread only.
struct Summary {
    unsigned intervals{}, slow{}, samples{};
    double fps{}, p99{}, mouse{}, handover{};
};
Summary summary();

}
