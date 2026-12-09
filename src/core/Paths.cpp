#include "Paths.hpp"

#include <windows.h>
#include <shlobj.h>

#include <vector>

namespace paths {

static std::filesystem::path rootDir;
static std::filesystem::path moduleDir;

void init(void* module) {
    std::vector<wchar_t> buf(512, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(static_cast<HMODULE>(module), buf.data(), DWORD(buf.size()));
        if (n == 0) break;
        if (n < buf.size() - 1) {
            moduleDir = std::filesystem::path(buf.data(), buf.data() + n).parent_path();
            break;
        }
        if (buf.size() >= 32768) {
            moduleDir = std::filesystem::path(buf.data(), buf.data() + n).parent_path();
            break;
        }
        buf.resize(buf.size() * 2, L'\0');
    }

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
