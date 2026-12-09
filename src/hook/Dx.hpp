#pragma once

#include <windows.h>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Resource;

namespace dx {

// Called every drawn frame with the game's finished image, before Facet draws over it, and once with nulls when
// the renderer goes away.
using ImageHook = void (*)(ID3D11Device*, ID3D11DeviceContext*, ID3D11Resource*);
void onImage(ImageHook hook);
// Called when the D3D11 device is rebuilt or released so modules can drop cached GPU objects.
void onDeviceLost(void (*hook)());

bool install();
// false when another program patched a slot after Facet and still calls through Facet
bool unhookTables();
bool retire(unsigned timeoutMs);
void release();
// logs the once-per-minute frame stats from Facet's background thread instead of the render thread
void flushPerfLog();

HWND window();
// frame time of Facet's own drawing, for the performance line in the menu
double overlayMs();

}
