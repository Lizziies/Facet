#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace download {

// called with the bytes on disk and the whole size (0 while unknown); returning false stops the download
using Progress = std::function<bool(uint64_t done, uint64_t total)>;

// fetches url into dest over http or https and picks up a partial file where it ended; true once dest is whole.
// error gets English text for the player, detail a line for the log
bool file(const std::string& url, const std::filesystem::path& dest, const Progress& progress, std::string& error, std::string& detail);

}
