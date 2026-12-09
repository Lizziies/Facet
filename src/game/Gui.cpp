#include "Gui.hpp"
#include "Memory.hpp"
#include "sig/Sigs.hpp"

#include <cmath>

namespace gui {

// GuiData hangs off the render context's client (ctx+0x10, then +0xa0). Its scale is at +0x5c and the inverse
// right behind it at +0x60, which makes a cheap check that the pointer is right.
float scale(uintptr_t ctx) {
    int client = sigs::offset("uictx.client"), gui = sigs::offset("client.guiData"), at = sigs::offset("guiData.scale");
    if (client < 0 || gui < 0 || at < 0) return 0.f;
    uintptr_t data = mem::pointer(mem::pointer(ctx + client) + gui);
    if (!data) return 0.f;
    float s = mem::get<float>(data + at), inv = mem::get<float>(data + at + 4);
    if (!(s >= 0.5f && s <= 16.f) || !(std::fabs(s * inv - 1.f) <= 0.01f)) return 0.f;
    return s;
}

}
