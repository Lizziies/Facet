#pragma once

#include <windows.h>

namespace input {

bool install(HWND window);
bool uninstall();

// Facet's own calls into the hooked functions pass through untouched
struct Ours {
    Ours();
    ~Ours();
};

// menu key, Esc, Ctrl+End and the key picker, about every 10 ms from Facet's own thread
void poll();

bool down(int vk);
// the menu frees the cursor from the game's clip, and puts cursor and clip back when it closes
void freeCursor();
void returnCursor();
// true while the game holds the mouse for the camera, false on its own screens
bool gameHasMouse();
// the same, as last seen by poll(), cheap enough for every input reading
bool gameMouse();
// the game has shown its own screen for a while and still does, so mouse motion turns no camera
bool gameScreen();
// lock-free render-thread check: a Minecraft screen (title, pause, settings, inventory) has shown for holdMs; with 0 an
// Esc pressed while playing counts at once, before the pause screen's cursor shows
bool menuScreen(unsigned holdMs = 250);
// While held, the game reads the right mouse button as up, as if it weren't pressed: no click happens, so nothing
// is sent. It lets go by itself when it isn't renewed within a moment, and only acts while the game has the mouse.
void holdUse(bool on);
bool holdingUse();
// right clicks that were held back
int heldUses();
// While one of the game's own screens is open, a mouse press (0 left, 1 right) for which test() returns true never
// reaches the game, its release included. Nothing is sent instead; the click just doesn't happen. nullptr ends it.
void guardClicks(bool (*test)(int button));
bool guardingClicks();
// a reading saw the button down: true when the game must not see it
bool swallowClick(int button);
// a reading saw the button up
void releaseClick(int button);
int swallowedClicks();
// presses that reached the game, kept while at least one module asks for them (CPS, Fight Stats); every on needs its off
void countClicks(bool on);
// presses of the left (0) or right (1) button within the last second; any thread
int clicksPerSecond(int button);
// every press counted so far, to notice a new one
unsigned clicksSoFar(int button);
// the key that opens the menu, Right Shift unless the player picked another one
int menuKey();
void setMenuKey(int vk);
// the check a saved menu key has to pass (the main client's and the game's keys), and a new look at it after the main
// client changed
void menuKeyClash(const char* (*clash)(int vk));
void refreshMenuKey();
// the next key pressed goes to the callback instead of the game (for the key picker in the menu)
void captureKey(void (*done)(int vk));
// ends a capture, but only the one that goes to `done`
void stopCapture(void (*done)(int vk));
bool capturingKey();

// Lock-free live keyboard/mouse state updated from GameInput and Win32 messages (for Keystrokes, Block Hit, etc.)
void setLiveKey(int vk, bool isDown);
void setLiveMouse(int button, bool isDown);
bool liveKey(int vk);
bool liveMouse(int button);
bool useButtonDown();

// Null Movement (client-side SOCD)
// mode: 0 = last key pressed wins, 1 = neutral (both suppressed)
void setNullMovement(bool on, bool includeWs, bool includeAd = true, int mode = 0, bool pauseSneak = false);
bool nullMovementAd();
int latestMovementKey(bool horizontal);
bool movementFiltered(bool horizontal);
void reportMovement(bool horizontal);
bool nullMovementOn();
bool nullMovementWs();
int nullMovementMode();
bool nullMovementPauseSneak();
bool nullMovementPausedNow();

// Inventory Lock keyboard filtering (Drop Lock + Container Hotbar 1-9 Lock)
void setDropLock(bool on, int dropVk);
void setHotbarLock(bool on);
void setContainerOpenHint(bool open);
bool hasKeyFilters();
bool shouldBlockKey(int vk);

// Mouse sensitivity scaling (source 0 = Zoom, source 1 = Bow Sensitivity)
void setMouseScale(int source, float scale);
float mouseScale();
float zoomScale();
float bowScale();

// Zoom scroll wheel interception
void setZoomWheel(bool active, void (*onWheel)(float notches));
bool zoomWheelActive();
void fireZoomWheel(float notches);

// Hold or toggle action bindings (id 0 = Zoom, id 1 = FreeLook, id 2 = Snaplook), automatically released on screens/menu/focus loss
void setActionKey(int id, int vk, bool holdMode, bool enabled, void (*onState)(bool active));

// Window handle and ClipCursor cache management for Display Changer
HWND window();
void resetClipCache();
bool currentMonitor(RECT& bounds);

// Measured client-side inventory open latency (ms from 'E' key down to cursor appearing; -1 until measured)
int lastInventoryOpenMs();

}
