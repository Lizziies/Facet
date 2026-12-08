#include "Client.hpp"
#include "Config.hpp"
#include "Guard.hpp"
#include "Log.hpp"
#include "Paths.hpp"
#include "game/Game.hpp"
#include "game/World.hpp"
#include "hook/Dx.hpp"
#include "hook/GameInput.hpp"
#include "hook/Hook.hpp"
#include "hook/Input.hpp"
#include "modules/Module.hpp"
#include "sig/Sigs.hpp"
#include "ui/Ui.hpp"

#include <atomic>

#ifndef FACET_VERSION
#define FACET_VERSION "dev"
#endif

namespace client {

static HMODULE self = nullptr;
static std::atomic<bool> unloadAsked{false};
static std::atomic<bool> unloadWaits{false};
static std::atomic<bool> leaving{false};

static void boot() {
    paths::init(self);
    logger::open();
    logger::info("facet {} loading", FACET_VERSION);
    guard::installNet();
    config::load();
    input::setMenuKey(config::read(config::root(), "menuKey", 0));
    sigs::load();
    if (!hook::init()) {
        logger::error("minhook init failed");
        return;
    }
    game::init();
    world::init();
    modules::init();
    if (!dx::install()) logger::error("overlay hooks failed, the menu stays off");
    logger::info("facet ready, press Right Shift in game");
}

// Order matters: the window and every hook let go first, then the renderer, so no game thread is inside Facet
// when the dll goes away.
static bool teardown() {
    leaving = true;
    ui::toggleMenu(false);
    modules::shutdown();
    game::shutdown();
    bool windowFree = input::uninstall();
    if (!dx::retire(1000)) logger::info("no frame to take the overlay down in, releasing it from facet's thread");
    bool tablesFree = dx::unhookTables();
    hook::disableAll();
    // freeing the dll under a thread that is still in a detour (a long Present, a nested window procedure) would
    // return it into unmapped code
    if (!hook::drain(3000)) {
        logger::warn("a game thread is still inside facet; facet stays loaded but does nothing");
        return false;
    }
    dx::release();
    config::save();
    if (!windowFree) {
        logger::warn("another program hooked the game window after facet; facet stays loaded but does nothing");
        return false;
    }
    if (!tablesFree) {
        logger::warn("another program patched the swapchain table after facet; facet stays loaded but does nothing");
        return false;
    }
    hook::shutdown();
    guard::removeNet();
    logger::info("facet unloaded");
    logger::close();
    return true;
}

static DWORD WINAPI run(void*) {
    boot();
    while (!unloadAsked) {
        input::poll();
        gameinput::tick();
        if (unloadWaits && !gameinput::offset()) unloadAsked = true;
        Sleep(10);
    }
    if (teardown()) FreeLibraryAndExitThread(self, 0);
    return 0;
}

void start(HMODULE module) {
    self = module;
    if (HANDLE t = CreateThread(nullptr, 0, run, nullptr, 0, nullptr)) CloseHandle(t);
}

// While the game still sees the mouse shifted by the menu, unhooking would turn the camera. The unload then waits
// for the next game screen (Esc), where the shift goes away unseen. A second Ctrl+End unloads right away.
void requestUnload() {
    ui::toggleMenu(false);
    if (unloadWaits || !gameinput::offset()) {
        unloadAsked = true;
        return;
    }
    unloadWaits = true;
    logger::info("unload waits for a game screen, so the camera does not turn");
}

bool unloadWaiting() { return unloadWaits && !unloadAsked; }
bool unloading() { return leaving; }
HMODULE module() { return self; }

}
