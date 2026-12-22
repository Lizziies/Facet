#pragma once

#include <windows.h>

#include <filesystem>
#include <string>

namespace update {

enum class State {
    idle,
    checking,
    available,
    // a beta is out and the player is on stable: offered once per version, never downloaded unasked
    offer,
    dismissed,
    downloading,
    applying,
    failed,
};

struct Status {
    State state = State::idle;
    std::string tag;
    std::string version;
    bool beta = false;
    float progress = 0.f;
    // English text, translated where it is drawn
    std::string error;
};

// waits for the replaced loader process if restarted after an update (safe before single-instance mutex)
void waitForProcess(DWORD waitedPid);
// removes the .old exe and staging leftovers after acquiring the single-instance mutex
void cleanupAfterStart(const std::filesystem::path& exePath, const std::filesystem::path& dllPath,
                       const std::string& expectedVersion);

// beta: betas update like releases; declined: the core version of the beta offer the player turned down
void start(const std::filesystem::path& exePath, HWND ownerWindow, bool beta, const std::string& declined);
void detachWindow();
void stop();

// starts downloading, verifying and installing the detected update
void begin();
void dismiss();
// takes the offered beta and keeps taking betas
void acceptBeta();
// the player switched betas on or off; checks again unless an update is on its way
void setBeta(bool on, const std::string& declined);

Status status();
bool pending();
bool restartRequested();

// reads major.minor.patch from the PE version resource, or empty if missing
std::string fileVersion(const std::filesystem::path& file);
// true only when Facet.dll's version matches this loader's FACET_VERSION
bool versionsMatch(const std::filesystem::path& dllPath);

}
