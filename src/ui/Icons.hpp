#pragma once

#include <imgui.h>

#include <string_view>

namespace icons {

// a module's pixel icon, `size` pixels wide; pass a size that is a multiple of 16 to keep every pixel sharp
void draw(ImDrawList* d, std::string_view id, ImVec2 at, float size, float alpha = 1.f);

}
