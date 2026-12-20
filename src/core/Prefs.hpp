#pragma once

#include <filesystem>
#include <string_view>

// Minecraft (26.0 and later, MCPE-235907) sometimes starts with a fresh options.txt: key and mouse bindings, video
// settings and the global resource packs go back to their defaults. Facet keeps a copy of both files from a healthy
// run and writes it back when it sees such a reset. Shared by the dll (while the game runs) and the loader (while
// it doesn't), so it uses nothing but the standard library and Windows.
namespace prefs {

using Sink = void (*)(std::string_view);

// root is %LOCALAPPDATA%\Facet; the copies live in root\settings. gameUsers replaces the game's folder of account
// profiles in its roaming data and is only for tools/prefstest, which must never touch the real one.
void init(const std::filesystem::path& root, Sink info, Sink warn, const std::filesystem::path& gameUsers = {});
// cheap to call often: it looks at the files every two seconds. inGame is true inside the game process.
void tick(bool inGame);

bool enabled();
void setEnabled(bool on);

// the dll calls this once the game ran a few minutes without a reset, so the next reset may be restored again
void healthy();
// takes the files as they are now as the new copy, for a reset the player wants to keep
void keepCurrent();

// when the game closes after a restore, its last write may be the defaults it still holds; this puts the copy back
// once more. Safe at process exit: it gives up instead of waiting for a lock another (already gone) thread held.
void finish();

struct Status {
    int profiles = 0;
    // seconds since the newest copy was taken, -1 without one
    long long backupAge = -1;
    int restored = 0;
    // a reset was put back while this game was running; it still uses the defaults until it restarts
    bool restartNeeded = false;
    // restored resets came back too often in a row, so the last one was kept
    bool gaveUp = false;
};
Status status();

}
