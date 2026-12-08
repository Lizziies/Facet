#include "Paths.hpp"

#include <windows.h>
#include <shlobj.h>

namespace paths {

static std::filesystem::path rootDir;
static std::filesystem::path moduleDir;

void init(void* module) {
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(static_cast<HMODULE>(module), buf, MAX_PATH);
    moduleDir = std::filesystem::path(buf).parent_path();

    PWSTR local = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) rootDir = std::filesystem::path(local) / L"Facet";
    CoTaskMemFree(local);
    if (rootDir.empty()) rootDir = moduleDir / L"FacetData";
    std::error_code ec;
    std::filesystem::create_directories(rootDir, ec);
}

const std::filesystem::path& root() { return rootDir; }
const std::filesystem::path& dllDir() { return moduleDir; }

}
