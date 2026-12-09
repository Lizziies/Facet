#pragma once

#include <windows.h>

#include <filesystem>
#include <string>

namespace update {

enum class State {
    idle,
    checking,
    available,
    dismissed,
    downloading,
    waitingForUnload,
    applying,
    failed,
};

struct Status {
    State state = State::idle;
    std::string tag;
    std::string version;
    float progress = 0.f;
    // English text, translated where it is drawn
    std::string error;
};

// waits for the replaced loader process if restarted after an update (safe before single-instance mutex)
void waitForProcess(DWORD waitedPid);
// removes .old backups and staging leftovers after acquiring the single-instance mutex
void cleanupAfterStart(const std::filesystem::path& exePath, const std::filesystem::path& dllPath,
                       const std::string& expectedVersion);

void start(const std::filesystem::path& exePath, const std::filesystem::path& dllPath, HWND ownerWindow);
void detachWindow();
void stop();

// starts downloading, verifying and installing the detected update
void begin();
void dismiss();

Status status();
bool pending();
bool restartRequested();

// reads major.minor.patch from the PE version resource, or empty if missing
std::string fileVersion(const std::filesystem::path& file);
// true only when Facet.dll's version matches this loader's FACET_VERSION
bool versionsMatch(const std::filesystem::path& dllPath);

}
