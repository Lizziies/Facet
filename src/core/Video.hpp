#pragma once

#include <filesystem>
#include <optional>

// VSync and the game's "Improved input response" as two separate switches. The game only turns improved input
// response on while its own VSync option is on (MCPE-230699), so with VSync off and improved input response on,
// options.txt gets VSync on and the dll presents with sync interval 0 instead of the 1 the game asks for. The loader
// owns the choice (video.ini in %LOCALAPPDATA%\Facet); the dll only reads it. Standard library and Windows only.
namespace video {

struct Choice {
    bool vsync = true;
    bool inputResponse = true;
    bool operator==(const Choice&) const = default;
};

// root is %LOCALAPPDATA%\Facet; without video.ini the player never chose and nothing is touched
std::optional<Choice> load(const std::filesystem::path& root);
bool save(const std::filesystem::path& root, Choice c);

// what the newest options.txt says, for a loader that has no video.ini yet
std::optional<Choice> fromGame();

// writes gfx_vsync and ctrl_improvedInputResponse into every profile's options.txt that differs; only while the game
// is closed, because the game writes its own values back. Returns how many files were changed, -1 if one failed.
int apply(Choice c);

// what options.txt has to say for a choice
bool gameVsync(Choice c);
// the dll turns the game's VSync into sync interval 0
bool presentsUnsynced(Choice c);

}
