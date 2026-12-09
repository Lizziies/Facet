#pragma once

#include <windows.h>

namespace client {

bool start(HMODULE self);
void requestUnload();
bool unloadWaiting();
bool unloading();
HMODULE module();

}
