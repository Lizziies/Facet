#pragma once

#include <cstdint>

namespace gui {

// pixels per GUI unit, read through a MinecraftUIRenderContext; 0 when the pointers behind it look wrong
float scale(uintptr_t renderContext);

}
