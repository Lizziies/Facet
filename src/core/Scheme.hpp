#pragma once

#include <filesystem>
#include <iterator>
#include <optional>

// The accent colour and whether Facet animates, shared by the menu's Look page and the loader's settings (look.ini in
// %LOCALAPPDATA%\Facet). Both write it, and each follows the other's change within two seconds. Standard library and
// Windows only.
namespace scheme {

// a light tint for what is on, and a deep shade of it for the menu's panel headers
struct Accent {
    const char* name;
    unsigned tint, header;
};
inline constexpr Accent accents[] = {
    {"Pink", 0xF28DB2, 0xB24C7A}, {"Violet", 0xB794F6, 0x7A4FC4}, {"Blue", 0x82AAFF, 0x3F69C2}, {"Aqua", 0x6ED3E0, 0x2A8E9E},
    {"Mint", 0x7DDBA6, 0x2F8F5E}, {"Gold", 0xF2C76E, 0xA8792A}, {"Coral", 0xFF9478, 0xC04F3A}, {"Silver", 0xD6D9E0, 0x6E7480},
};
inline constexpr int count = int(std::size(accents));

struct Choice {
    // one of the accents, or `count` for the player's own colour
    int accent = 0;
    // runs round the colour wheel in place of the accent
    bool rainbow = false;
    bool motion = true;
    // the player's own accent as 0xRRGGBB, kept as `own=` and used while accent is `count`
    unsigned own = accents[0].tint;
    bool operator==(const Choice&) const = default;
};

// the light tint and the header shade of a choice's accent, the player's own included (not the rainbow)
unsigned tintOf(const Choice& c);
unsigned headerOf(const Choice& c);

// root is %LOCALAPPDATA%\Facet; without look.ini the player never chose
std::optional<Choice> load(const std::filesystem::path& root);
bool save(const std::filesystem::path& root, Choice c);

// where the rainbow stands after this many seconds: once round the colour wheel every 12 s
float rainbowHue(double seconds);
// the rainbow's tint and header shade at a point of the colour wheel; any hue wraps round
unsigned rainbowTint(float hue);
unsigned rainbowHeader(float hue);

}
