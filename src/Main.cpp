#include "core/Client.hpp"
#include "core/Prefs.hpp"
#include "hook/Display.hpp"
#include "hook/Dx.hpp"
#include "ui/Ui.hpp"

#include <windows.h>

#include <string>

static HANDLE once = nullptr;

// read by tools/bench after every Present: what the overlay cost on the CPU and how much it drew
extern "C" __declspec(dllexport) double facetOverlayMs() { return dx::overlayMs(); }
extern "C" __declspec(dllexport) int facetOverlayVertices() { return ui::lastVertices(); }

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID exiting) {
    // the game is closing: every other thread is gone, and its last options write may have been the defaults again
    if (reason == DLL_PROCESS_DETACH) {
        display::emergencyRestore();
        if (exiting) prefs::finish();
    }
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
    if (!client::start(module)) {
        CloseHandle(once);
        once = nullptr;
        return FALSE;
    }
    return TRUE;
}
