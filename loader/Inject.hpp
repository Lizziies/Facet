#pragma once

#include <windows.h>

#include <filesystem>
#include <cstdint>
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
    // clients that are in the game but still setting themselves up
    std::vector<std::string> starting;
    // changes whenever a dll is loaded into or unloaded from the game
    size_t modules = 0;
    // the module list could not be read this time; clients are stale and facet only reflects the mutex
    bool unknown = false;
    // process could not be inspected due to missing elevation (ERROR_ACCESS_DENIED)
    bool accessDenied = false;
};

// totals since the game started, for telling its loading screen from its main menu
struct Activity {
    uint64_t io = 0;
    // 100 ns units
    uint64_t cpu = 0;
    uint64_t age = 0;
    uint64_t committed = 0;
};

enum class Result { ok, missing, noAccess, noMemory, writeFailed, threadFailed, timeout, rejected };

std::optional<Game> scan();
std::optional<Activity> activity(DWORD pid);
bool alive(DWORD pid);
DWORD grant(const std::filesystem::path& dll);
Result load(DWORD pid, const std::filesystem::path& dll);
const char* describe(Result r);

}
