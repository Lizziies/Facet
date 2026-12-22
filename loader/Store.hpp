#pragma once

#include <atomic>
#include <filesystem>
#include <optional>
#include <string>

namespace store {

// Minecraft as Windows has it installed for this user (Microsoft Store or Xbox app)
struct Install {
    // the package version, e.g. 1.26.7101.0 for the game's 1.26.71.1
    std::string package;
    std::filesystem::path folder;
};

std::optional<Install> installed();

// Windows installs the official package and checks on the way that the signed-in Microsoft account owns Minecraft. An
// installed Minecraft is replaced by this version; its worlds and settings live outside the package and stay.
// error gets English text for the player, detail a line for the log. With leaving set it stops waiting and lets Windows
// finish on its own.
bool install(const std::filesystem::path& msixvc, const std::atomic<bool>& leaving, std::string& error, std::string& detail);

// copies a file of the installed game by a process inside the game's package, which can read files Windows keeps
// from other programs
bool copyInside(const std::filesystem::path& from, const std::filesystem::path& to, const std::atomic<bool>& leaving);

}
