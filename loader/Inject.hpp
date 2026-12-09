#pragma once

#include <windows.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace inject {

struct Game {
    DWORD pid = 0;
    bool window = false;
    bool facet = false;
    std::string version;
    std::vector<std::string> clients;
    // a client that is on its way in: its launcher runs, or a proxy dll in the game folder will load one ("client"
    // when its name is unknown), but its own dll isn't in yet
    std::string pending;
    // changes whenever a dll is loaded into or unloaded from the game
    size_t modules = 0;
    // the module list could not be read this time; clients are stale and facet only reflects the mutex
    bool unknown = false;
    // process could not be inspected due to missing elevation (ERROR_ACCESS_DENIED)
    bool accessDenied = false;
};

enum class Result { ok, missing, noAccess, noMemory, writeFailed, threadFailed, timeout, rejected };

std::optional<Game> scan();
bool alive(DWORD pid);
DWORD grant(const std::filesystem::path& dll);
Result load(DWORD pid, const std::filesystem::path& dll);
const char* describe(Result r);

}
