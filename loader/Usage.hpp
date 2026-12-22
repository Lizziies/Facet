#pragma once

#include <filesystem>

// The anonymous usage count: once a day, after Facet has loaded into the game, the loader sends the random id in
// usage.ini and its version to the website's counter, on a thread of its own and never from the game. Turned off,
// usage.ini goes and nothing is sent.
namespace usage {

// root is %LOCALAPPDATA%\Facet
void start(const std::filesystem::path& root, bool on);
void stop();
void setOn(bool on);
// Facet is in the game right now; cheap enough for the worker's 500 ms scan
void inGame();

}
