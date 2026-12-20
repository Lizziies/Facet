#pragma once

#include <cstdint>

// Shared IClientInstance pointer observed from multiple hooks (crosshair, item slots, world render, GUI scale)
// so breaking one hook never starves Options, Fullbright or MC GUI Scale.
namespace gameclient {

void see(uintptr_t client);
uintptr_t get();
void clear();

}
