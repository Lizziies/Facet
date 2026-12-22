#pragma once

#include "core/MainClient.hpp"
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
    // the window is up but the game has not reached its main menu yet; Facet waits for it
    bool loading = false;
    bool facet = false;
    std::string version;
    std::vector<std::string> clients;
    // the main client from client.ini by name, empty without one, and whether it is in the game and set up
    std::string main;
    bool mainIn = false;
    // the client Facet lets go first ("client" when its name is unknown) and the seconds until Facet loads anyway;
    // empty and 0 while it isn't waiting for one, 0 as well while an automatic load waits for the main client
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
// the player is in the game: its window is the one in front
bool gameInFront();

// arms the loader: injects now if the game is ready, otherwise as soon as it is
void request();
void cancel();
void setAuto(bool on);
// with a main client an automatic load waits until it is in the game; options.txt only gets the VSync choice while
// Facet sets VSync itself
void setMain(mainclient::Choice c);
// pauses auto-inject and manual inject while an update downloads and replaces the loader
void setUpdatePending(bool on);
// video.ini has a new choice: options.txt gets it now if the game is closed, otherwise once it is, and again after
// every game session
void videoChanged();

}
