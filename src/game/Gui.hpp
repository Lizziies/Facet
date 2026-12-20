#pragma once

#include <cstdint>

namespace gui {

void init();

// pixels per GUI unit, read through a MinecraftUIRenderContext; 0 when the pointers behind it look wrong
float scale(uintptr_t renderContext);

// MC GUI Scale override via GuiData::_calculateGuiScale and ClientInstance::_updateGuiScale
bool overrideAvailable();
void setScaleOverride(bool on, float customScale);

}
