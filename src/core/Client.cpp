#include "Client.hpp"
#include "Config.hpp"
#include "Guard.hpp"
#include "Lang.hpp"
#include "Log.hpp"
#include "Paths.hpp"
#include "Prefs.hpp"
#include "Video.hpp"
#include "game/Allocator.hpp"
#include "game/Game.hpp"
#include "game/Options.hpp"
#include "game/UiWork.hpp"
#include "game/World.hpp"
#include "hook/Dx.hpp"
#include "hook/Frames.hpp"
#include "hook/GameInput.hpp"
#include "hook/Hook.hpp"
#include "hook/Input.hpp"
#include "hook/Seconds.hpp"
#include "hook/Stalls.hpp"
#include "modules/ItemIcons.hpp"
#include "modules/Module.hpp"
#include "modules/SettingsGuard.hpp"
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"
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

// -1 without a choice, else bit 0 VSync and bit 1 improved input response
static std::atomic<int> videoBits{-1};
// the same for what options.txt held when Facet started
static std::atomic<int> gameBits{-1};

static int bitsOf(std::optional<video::Choice> c) { return c ? int(c->vsync) | int(c->inputResponse) << 1 : -1; }

static std::optional<video::Choice> choiceOf(int bits) {
    if (bits < 0) return std::nullopt;
    return video::Choice{bool(bits & 1), bool(bits & 2)};
}

static void applyVideo(std::optional<video::Choice> choice) {
    videoBits.store(bitsOf(choice), std::memory_order_relaxed);
    dx::unsync(choice && video::presentsUnsynced(*choice));
    if (choice) gameopts::want(video::gameVsync(*choice), choice->inputResponse);
}

// The loader keeps the player's VSync choice in video.ini. With VSync off there, options.txt may still have the
// game's VSync on, which the game needs for improved input response, so Facet takes the sync out of the Presents.
static void watchVideo() {
    static ULONGLONG next = 0;
    const ULONGLONG now = GetTickCount64();
    if (now < next) return;
    next = now + 2000;
    applyVideo(video::load(paths::root()));
}

static void boot() {
    paths::init(self);
    logger::open();
    logger::info("facet {} loading", FACET_VERSION);
    guard::installNet();
    i18n::german();
    config::load();
    input::setMenuKey(config::read(config::root(), "menuKey", 0));
    theme::preloadHero();
    ui::prepare();
    sigs::load();
    if (!hook::init()) {
        logger::error("minhook init failed");
        return;
    }
#ifdef FACET_BASELINE
    logger::info("baseline build: no game hooks, the game's allocator left as it is");
#else
    alloc::tune();
#endif
    game::init();
    world::init();
    gameopts::init();
#if defined(FACET_PLAYTEST) && !defined(FACET_BASELINE)
    uiwork::install();
#endif
    prefs::init(paths::root(), [](std::string_view m) { logger::write("info", m); }, [](std::string_view m) { logger::write("warn", m); });
    modules::init();
    gameBits.store(bitsOf(video::fromGame()), std::memory_order_relaxed);
    watchVideo();
    if (!dx::install()) logger::error("overlay hooks failed, the menu stays off");
    logger::info("facet ready, press Right Shift in game");
}

// Order matters: hooks and swapchain tables come down and park before draining, then the window subclass is
// restored, so no render or game thread can re-hook anything or return into unmapped code after unload.
static bool teardown() {
    leaving = true;
    ui::toggleMenu(false);
    modules::shutdown();
    game::shutdown();
    if (!dx::retire(1000)) logger::info("no frame to take the overlay down in, releasing it from facet's thread");
    bool tablesFree = dx::unhookTables();
    // disable and park relays before draining so other overlays copying our prologues stop entering Facet
    hook::shutdown();
    bool windowFree = input::uninstall();
    // freeing the dll under a thread that is still in a detour (a long Present, a nested window procedure) would
    // return it into unmapped code
    if (!hook::drain(3000)) {
        logger::warn("a game thread is still inside facet; facet stays loaded but does nothing");
        return false;
    }
    input::holdUse(false);
    alloc::restore();
    dx::release();
    icons::flushDisk();
    config::save();
    if (!windowFree) {
        logger::warn("another program hooked the game window after facet; facet stays loaded but does nothing");
        return false;
    }
    if (!tablesFree) {
        logger::warn("another program patched the swapchain table after facet; facet stays loaded but does nothing");
        return false;
    }
    guard::removeNet();
    stalls::close();
    seconds::close();
    logger::info("facet unloaded");
    logger::close();
    return true;
}

static DWORD WINAPI run(void*) {
    boot();
    logger::flush();
    ULONGLONG nextLog = GetTickCount64() + 250;
    while (!unloadAsked) {
        input::poll();
        gameinput::tick();
        config::tick();
        settingsguard::tick();
        watchVideo();
        i18n::tick();
        icons::flushDisk();
        frames::flushLog();
#ifdef FACET_PLAYTEST
        stalls::watch();
        seconds::tick();
        uiwork::minute();
#endif
        const auto now = GetTickCount64();
        if (now >= nextLog) {
            logger::flush();
            nextLog = now + 250;
        }
        if (unloadWaits && !gameinput::offset()) unloadAsked = true;
        Sleep(10);
    }
    if (teardown()) FreeLibraryAndExitThread(self, 0);
    // A refused unload parks Facet but also ends this worker; no more producers should queue logs.
    logger::close();
    return 0;
}

bool start(HMODULE module) {
    self = module;
    HANDLE t = CreateThread(nullptr, 0, run, nullptr, 0, nullptr);
    if (!t) return false;
    CloseHandle(t);
    return true;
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

std::optional<video::Choice> videoChoice() { return choiceOf(videoBits.load(std::memory_order_relaxed)); }

std::optional<video::Choice> gameVideo() { return choiceOf(gameBits.load(std::memory_order_relaxed)); }

void chooseVideo(video::Choice c) {
    if (!video::save(paths::root(), c)) logger::warn("video: video.ini could not be written");
    applyVideo(c);
}

}
