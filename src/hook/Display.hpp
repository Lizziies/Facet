#pragma once

#include <windows.h>

#include <string>
#include <vector>

// Crash-safe Display Changer backend:
// - Enumerates display modes strictly matching the monitor's current refresh rate (Hz) and bit depth.
// - Fullscreen mode switches monitor resolution via CDS_FULLSCREEN and fills the entire monitor borderlessly.
// - 10-second on-screen "Keep?" confirmation reverts automatically without user click.
// - Restores automatically on Alt+Tab, disable, Restore button, unload, game exit, and hard crash (watchdog + VEH/UEF + CDS_FULLSCREEN).
namespace display {

struct Mode {
    int w = 0;
    int h = 0;
    int hz = 0;
    int bpp = 0;
    bool native = false;
};

struct Monitor {
    std::wstring device;
    RECT bounds{};
    bool primary = false;
    int nativeW = 0;
    int nativeH = 0;
    int hz = 0;
    int bpp = 0;
    std::vector<Mode> modes;
};

struct Request {
    bool fullscreen = true;  // true = real monitor resolution (CDS_FULLSCREEN), false = borderless/window size only
    bool borderless = true;  // used in window-size mode
    bool reapplyOnFocus = true;
    int monitorIdx = -1;     // -1 = current monitor of game window
    int w = 0;
    int h = 0;
    bool restore = false;
};

// Monitor enumeration (strictly filtered to current monitor refresh rate & bit depth).
// The list for the module's page, empty until Facet's worker has filled it; any thread, never waits.
std::vector<Monitor> monitors();
// Fills it right away; never on the render thread.
void refresh();
int activeMonitorIndex(HWND window, const std::vector<Monitor>& mons);
void invalidateCache();

// Called from DisplayChanger module (posts async command to game window thread).
void request(const Request& req);
void setReapplyOnFocus(bool on);

// Called on window thread from Input.cpp WndProc.
void handleWindowCommand(HWND w);
void onActivateApp(HWND w, bool active);
void onDestroy(HWND w);

// Called from Ui.cpp (render thread) and Client.cpp (worker/teardown).
bool confirmPending();
void cancelConfirm();
void drawConfirmOverlay();
void tick();
void shutdown();

// Lock-free emergency revert safe from crash handler / DllMain process detach.
void emergencyRestore();

// Status for UI readout.
struct Status {
    bool modeActive = false;
    bool suspended = false;
    bool confirming = false;
    int w = 0, h = 0, hz = 0;
    int nativeW = 0, nativeH = 0;
    bool watchdogRunning = false;
};
Status status();

}
