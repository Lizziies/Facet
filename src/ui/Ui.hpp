#pragma once

#include <windows.h>

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace ui {

// compiles the menu's shaders on Facet's thread, ahead of the first frame on the render thread
void prepare();
bool init(HWND window, ID3D11Device* device, ID3D11DeviceContext* context);
bool frame();
void unbind();
void shutdown();

// nothing to show: the overlay skips the whole ImGui frame, so a closed menu costs nothing
bool wantsFrame();

bool menuOpen();
// how often the menu was opened
unsigned timesOpened();
// the menu takes mouse and keyboard; false again the moment it starts closing
bool capturing();
// true while an ImGui text input field is focused
bool typing();
void toggleMenu(bool open);

// window thread: messages are queued and handed to ImGui on the render thread
bool wndProc(HWND window, UINT msg, WPARAM wp, LPARAM lp);
void mouseButton(int button, bool down);
void mouseWheel(float notches);

// vertices of the last overlay frame, for tools/bench
int lastVertices();
float scale();
ID3D11Device* device();

}
