#pragma once

#include <windows.h>

#include <filesystem>
#include <system_error>

namespace files {

// libstdc++'s std::filesystem::copy_file answers EEXIST on Windows whenever the target exists, under
// overwrite_existing and skip_existing alike, so the MinGW build never replaced a file that was already there.
inline bool copy(const std::filesystem::path& from, const std::filesystem::path& to, bool overwrite, std::error_code& ec) {
    if (CopyFileW(from.c_str(), to.c_str(), overwrite ? FALSE : TRUE)) {
        ec.clear();
        return true;
    }
    const DWORD error = GetLastError();
    if (!overwrite && (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS)) {
        ec.clear();
        return false;
    }
    ec.assign(int(error), std::system_category());
    return false;
}

// moves a finished file over the old one in one step, so a reader sees either the old file or the new one
inline bool replace(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& ec) {
    if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        ec.clear();
        return true;
    }
    ec.assign(int(GetLastError()), std::system_category());
    return false;
}

}
