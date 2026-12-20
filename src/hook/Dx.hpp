#pragma once

#include <windows.h>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Resource;

namespace dx {

// Hooks called every drawn frame with the game's finished image, before PostFx and ImGui draw over it,
// and once with nulls when the renderer goes away.
using ImageHook = void (*)(ID3D11Device*, ID3D11DeviceContext*, ID3D11Resource*);
void onImage(ImageHook hook);
// Hooks called after PostFx (e.g., Motion Blur / Saturation) and before ImGui draws, e.g., frosted glass.
void onPostImage(ImageHook hook);
// Called when the D3D11 device is rebuilt or released so modules can drop cached GPU objects.
void onDeviceLost(void (*hook)());

// Presents on the game's swapchain go out with sync interval 0 even while the game asks for VSync
void unsync(bool on);

bool install();
// Besides the inline hooks, the swapchain table can point at Facet as well, for overlays that put dxgi's first bytes
// back. Off next to clients that hook again from that table.
void tables(bool on);
// false when another program patched a slot after Facet and still calls through Facet
bool unhookTables();
bool retire(unsigned timeoutMs);
void release();

HWND window();
// frame time of Facet's own drawing, for the performance line in the menu
double overlayMs();

}
