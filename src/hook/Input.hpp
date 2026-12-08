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
// While held, the game reads the right mouse button as up, as if it weren't pressed: no click happens, so nothing
// is sent. It lets go by itself when it isn't renewed within a moment, and only acts while the game has the mouse.
void holdUse(bool on);
bool holdingUse();
// right clicks that were held back
int heldUses();
// the key that opens the menu, Right Shift unless the player picked another one
int menuKey();
void setMenuKey(int vk);
// the next key pressed goes to the callback instead of the game (for the key picker in the menu)
void captureKey(void (*done)(int vk));
bool capturingKey();

}
