#include "Paths.hpp"

#include <windows.h>
#include <shlobj.h>

#include <string>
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

namespace {

struct Show {
    std::wstring folder;
    HMODULE held;
};

// keeps Facet loaded until Explorer has started
DWORD WINAPI showThread(void* p) {
    auto* job = static_cast<Show*>(p);
    std::error_code ec;
    std::filesystem::create_directories(job->folder, ec);
    std::wstring cmd = L"explorer.exe \"" + job->folder + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    HMODULE held = job->held;
    delete job;
    FreeLibraryAndExitThread(held, 0);
}

}

void show(const std::filesystem::path& folder) {
    HMODULE held = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&showThread), &held)) return;
    auto* job = new Show{folder.wstring(), held};
    HANDLE t = CreateThread(nullptr, 0, showThread, job, 0, nullptr);
    if (t) {
        CloseHandle(t);
        return;
    }
    delete job;
    FreeLibrary(held);
}

}
