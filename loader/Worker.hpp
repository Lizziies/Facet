#pragma once

#include "core/Video.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace worker {

enum class Phase { idle, armed, injecting, done, failed };

struct Status {
    bool game = false;
    bool window = false;
    bool facet = false;
    std::string version;
    std::vector<std::string> clients;
    // the client Facet lets go first ("client" when its name is unknown) and the seconds until Facet loads anyway;
    // empty and 0 while it isn't waiting for one
    std::string waitFor;
    int waitLeft = 0;
    Phase phase = Phase::idle;
    // English text, translated where it is drawn
    std::string error;
    bool aclFailed = false;
    bool versionMismatch = false;
    bool updatePending = false;
    int injections = 0;
    // a VSync choice made while the game runs; options.txt gets it once the game is closed
    bool videoPending = false;
};

// root is %LOCALAPPDATA%\Facet, where video.ini keeps the player's VSync choice
void start(const std::filesystem::path& dll, const std::filesystem::path& root);
void stop();
Status status();

// arms the loader: injects now if the game is ready, otherwise as soon as it is
void request();
void cancel();
void setAuto(bool on);
// pauses auto-inject and manual inject while an update downloads and replaces the loader
void setUpdatePending(bool on);
// video.ini has a new choice: options.txt gets it now if the game is closed, otherwise once it is, and again after
// every game session
void videoChanged();

}
