#include "core/Client.hpp"

#include <windows.h>

#include <string>

static HANDLE once = nullptr;

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_DETACH && once) {
        CloseHandle(once);
        once = nullptr;
    }
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    // a second copy from another path would hook everything twice
    std::wstring name = L"Local\\FacetLoaded-" + std::to_wstring(GetCurrentProcessId());
    once = CreateMutexW(nullptr, FALSE, name.c_str());
    if (!once || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (once) CloseHandle(once);
        once = nullptr;
        return FALSE;
    }
    DisableThreadLibraryCalls(module);
    client::start(module);
    return TRUE;
}
