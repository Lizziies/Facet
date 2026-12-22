#include "Client.hpp"
#include "Clipboard.hpp"
#include "Config.hpp"
#include "Guard.hpp"
#include "Lang.hpp"
#include "Log.hpp"
#include "MainClient.hpp"
#include "Scheme.hpp"
#include "Paths.hpp"
#include "Prefs.hpp"
#include "Sound.hpp"
#include "Video.hpp"
#include "game/Allocator.hpp"
#include "game/Camera.hpp"
#include "game/Chat.hpp"
#include "game/ClientInstance.hpp"
#include "game/Game.hpp"
#include "game/Gui.hpp"
#include "game/Options.hpp"
#include "game/Render3D.hpp"
#include "game/RenderHooks.hpp"
#include "game/UiWork.hpp"
#include "game/World.hpp"
#include "hook/Display.hpp"
#include "hook/Dx.hpp"
#include "hook/Frames.hpp"
#include "hook/GameInput.hpp"
#include "hook/Hook.hpp"
#include "hook/Input.hpp"
#include "hook/Net.hpp"
#include "hook/PostFx.hpp"
#include "hook/Seconds.hpp"
#include "hook/Stalls.hpp"
#include "modules/ItemIcons.hpp"
#include "modules/Module.hpp"
#include "modules/Profiles.hpp"
#include "modules/SettingsGuard.hpp"
#ifdef FACET_SELFTEST
#include "SelfTest.hpp"
#endif
#include "sig/Sigs.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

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
// the main client in bits 0 and 1, Facet's own camera and input in bit 2; -1 before client.ini was read
static std::atomic<int> mainBits{-1};
// the accent in bits 0 to 3, the rainbow in bit 4 and the animations in bit 5; -1 before look.ini was read
static std::atomic<long long> schemeBits{-1};
static std::atomic<bool> schemeUnsaved{false};
// a pick on the Info page waits here until Facet's worker has written video.ini
static std::mutex videoLock;
static bool videoUnsaved = false;

static int bitsOf(std::optional<video::Choice> c) { return c ? int(c->vsync) | int(c->inputResponse) << 1 : -1; }

static std::optional<video::Choice> choiceOf(int bits) {
    if (bits < 0) return std::nullopt;
    return video::Choice{bool(bits & 1), bool(bits & 2)};
}

static void applyVideo(std::optional<video::Choice> choice) {
    videoBits.store(bitsOf(choice), std::memory_order_relaxed);
    // a main client in charge of the camera gets the Presents and the game's options as they come
    const bool own = facetFeel();
    dx::unsync(own && choice && video::presentsUnsynced(*choice));
    if (own && choice) gameopts::want(video::gameVsync(*choice), choice->inputResponse);
    else gameopts::leave();
}

// Runtime coexistence detection: when no other main client is loaded in this Minecraft process, Facet runs
// standalone and C/F/L keys and camera/input belong to Facet. When Flarial or OderSo is actually present, Facet
// detects it automatically and yields duplicate keys and modules.
static mainclient::Kind detectMainRuntime() {
    if (GetModuleHandleW(L"Flarial.Client.Release.dll") || GetModuleHandleW(L"Flarial.Client.Beta.dll"))
        return mainclient::Kind::flarial;
    if (HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, L"Flarial")) {
        CloseHandle(m);
        return mainclient::Kind::flarial;
    }
    if (GetModuleHandleW(L"pacer.dll")) return mainclient::Kind::oderso;
    // the loader's test: OderSo's dll carries its name or is named after the game version, e.g. 1.26.65.dll
    HMODULE mods[1024];
    DWORD need = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &need)) return mainclient::Kind::none;
    std::vector<HMODULE> now(mods, mods + std::min<size_t>(need / sizeof(HMODULE), std::size(mods)));
    std::ranges::sort(now);
    // Asking for one name walks the whole list, so asking for every one of the game's dlls held this thread, and with
    // it the menu key, up for a moment every two seconds. Only the ones that are new get asked.
    static std::vector<HMODULE> known;
    static HMODULE oderso = nullptr;
    if (!std::ranges::binary_search(now, oderso)) oderso = nullptr;
    std::vector<HMODULE> asked;
    asked.reserve(now.size());
    for (HMODULE m : now) {
        if (!std::ranges::binary_search(known, m)) {
            wchar_t name[MAX_PATH]{};
            // one that is still being loaded may have no name yet, so it gets asked again
            if (!K32GetModuleBaseNameW(GetCurrentProcess(), m, name, MAX_PATH)) continue;
            std::wstring n(name);
            for (auto& ch : n) ch = wchar_t(towlower(ch));
            if (n.find(L"oderso") != n.npos || (n.starts_with(L"1.2") && n.ends_with(L".dll"))) oderso = m;
        }
        asked.push_back(m);
    }
    known = std::move(asked);
    if (oderso) return mainclient::Kind::oderso;
    return mainclient::Kind::none;
}

// Flarial hooks Present again from the swapchain table of every swapchain the game makes, and its kiero copies the
// table when Flarial loads; an entry pointing into Facet would have it hook Facet and call itself in a circle. A
// Flarial picked in the loader counts too, because it may load after Facet.
static bool flarialNear(mainclient::Choice picked, mainclient::Kind live) {
    return picked.main == mainclient::Kind::flarial || live == mainclient::Kind::flarial;
}

static void applyMain(mainclient::Choice fileChoice) {
    const mainclient::Kind live = detectMainRuntime();
    mainclient::Choice c = fileChoice;
    if (live != mainclient::Kind::none) {
        c.main = live;
    } else {
        // No other client is injected into this process -> standalone mode!
        c.main = mainclient::Kind::none;
    }
    const int bits = int(c.main) | int(c.own) << 2;
    const int tables = flarialNear(fileChoice, live) ? 0 : 1;
    static int tablesNow = -1;
    if (std::exchange(tablesNow, tables) != tables) {
        dx::tables(tables == 1);
        if (!tables) logger::info("overlay: swapchain table left alone next to flarial, present stays hooked inline");
    }
    if (mainBits.exchange(bits, std::memory_order_relaxed) == bits) return;
    input::refreshMenuKey();
    modules::mainChanged();
    if (c.main == mainclient::Kind::none) logger::info("main client: none (standalone), facet owns camera, input and hotkeys");
    else logger::info("main client: {} detected in process, camera and input from {}", mainclient::key(c.main), c.own ? "facet" : mainclient::key(c.main));
}

// the accent in the low four bits (8 is the own colour), the switches above it and the own colour from bit 8
static long long bitsOf(scheme::Choice c) { return c.accent | int(c.rainbow) << 4 | int(c.motion) << 5 | (long long)(c.own & 0xFFFFFF) << 8; }

// The loader keeps the player's main client in client.ini and the VSync choice in video.ini. With VSync off there,
// options.txt may still have the game's VSync on, which the game needs for improved input response, so Facet takes
// the sync out of the Presents. The accent comes from look.ini, which the loader's settings write as well.
static void watchChoices() {
    // a pick on the Look page is written here, so the menu never touches a file while it draws
    if (schemeUnsaved.exchange(false) && !scheme::save(paths::root(), schemeChoice()))
        logger::warn("look: look.ini could not be written");
    std::optional<video::Choice> picked;
    {
        std::scoped_lock g(videoLock);
        if (std::exchange(videoUnsaved, false)) picked = videoChoice();
    }
    if (picked && !video::save(paths::root(), *picked)) logger::warn("video: video.ini could not be written");
    static ULONGLONG next = 0;
    const ULONGLONG now = GetTickCount64();
    if (now < next) return;
    next = now + 2000;
    applyMain(mainclient::load(paths::root()).value_or(mainclient::Choice{}));
    const auto fromFile = video::load(paths::root());
    {
        // a pick that is not written yet wins over the file; applied again for a main client that changed
        std::scoped_lock g(videoLock);
        applyVideo(videoUnsaved ? videoChoice() : fromFile);
    }
    // a pick on the Look page that is not written yet, or comes while the file is read, wins over the file
    long long seen = schemeBits.load();
    if (schemeUnsaved.load()) return;
    schemeBits.compare_exchange_strong(seen, bitsOf(scheme::load(paths::root()).value_or(scheme::Choice{})));
}

static void boot() {
    paths::init(self);
    logger::open();
    logger::info("facet {} loading", FACET_VERSION);
    i18n::german();
    config::load();
    input::menuKeyClash(theme::keyConflict);
    input::setMenuKey(config::read(config::root(), "menuKey", 0));
    ui::prepare();
    postfx::prepare();
    // Detect runtime main client before initializing hooks and modules so coexistence yields cleanly from frame 0.
    applyMain(mainclient::load(paths::root()).value_or(mainclient::Choice{}));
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
    camera::init();
    gamechat::init();
    gui::init();
    render3d::init();
    renderhooks::init();
#if defined(FACET_PLAYTEST) && !defined(FACET_BASELINE)
    uiwork::install();
#endif
    prefs::init(paths::root(), [](std::string_view m) { logger::write("info", m); }, [](std::string_view m) { logger::write("warn", m); });
    modules::init();
    profiles::init();
#ifdef FACET_SELFTEST
    selftest::start();
#endif
    gameBits.store(bitsOf(video::fromGame()), std::memory_order_relaxed);
    // dx::install() creates DXGI hooks and calls hook::enableAll() once for all created hooks (single thread suspend).
    if (!dx::install()) logger::error("overlay hooks failed, the menu stays off");
    watchChoices();
    logger::info("facet ready, press Right Shift in game");
}

// Order matters: hooks and swapchain tables come down and park before draining, then the window subclass is
// restored, so no render or game thread can re-hook anything or return into unmapped code after unload.
static bool teardown() {
    leaving = true;
    ui::toggleMenu(false);
    display::shutdown();
    modules::shutdown();
    renderhooks::shutdown();
    gameopts::shutdown();
    game::shutdown();
    gameclient::clear();
    if (!dx::retire(1000)) logger::info("no frame to take the overlay down in, releasing it from facet's thread");
    bool tablesFree = dx::unhookTables();
    // disable and park relays before draining so other overlays copying our prologues stop entering Facet
    hook::shutdown();
    net::stop();
    bool soundFree = sound::stop();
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
    profiles::tick();
    if (!windowFree) {
        logger::warn("another program hooked the game window after facet; facet stays loaded but does nothing");
        return false;
    }
    if (!tablesFree) {
        logger::warn("another program patched the swapchain table after facet; facet stays loaded but does nothing");
        return false;
    }
    if (!soundFree) {
        logger::warn("the sound thread is still running; facet stays loaded but does nothing");
        return false;
    }
    guard::removeNet();
    stalls::close();
    seconds::close();
    logger::info("facet unloaded");
    logger::close();
    return true;
}

#ifdef FACET_SELFTEST
// The menu key and Keep Moving wait for this thread, so a job that holds it up says so.
struct Slow {
    explicit Slow(const char* job) : name(job), from(GetTickCount64()) {}
    ~Slow() {
        if (const auto ms = GetTickCount64() - from; ms >= 40) logger::warn("worker: {} took {} ms", name, ms);
    }
    const char* name;
    ULONGLONG from;
};
#endif

// An exception nobody catches on this thread (a file another program locks, a broken options.txt) ends the game, so
// every job runs guarded and a failed one costs only itself.
static DWORD WINAPI run(void*) {
    guard::Untimed worker;
    guard::installNet();
    if (!guard::call("start", boot)) logger::error("facet did not start completely");
    logger::flush();
    struct Job {
        const char* name;
        void (*run)();
        guard::Rest rest;
    };
    Job jobs[] = {
        {"display", display::tick, {}},
        {"gameinput", gameinput::tick, {}},
        {"config", config::tick, {}},
        {"clipboard", [] { clip::tick(ui::menuOpen()); }, {}},
        {"profiles", profiles::tick, {}},
        {"module work", modules::work, {}},
        {"settings guard", settingsguard::tick, {}},
        {"choices", watchChoices, {}},
        {"language", i18n::tick, {}},
        {"icon files", icons::flushDisk, {}},
        {"frame log", frames::flushLog, {}},
    };
    ULONGLONG nextLog = GetTickCount64() + 250;
    while (!unloadAsked) {
        // never rests: the menu key and unloading hang on it
        guard::call("input poll", input::poll);
        for (auto& j : jobs) {
#ifdef FACET_SELFTEST
            Slow watch(j.name);
#endif
            guard::call(j.rest, j.name, j.run);
        }
#ifdef FACET_SELFTEST
        {
            Slow watch("selftest");
            selftest::tick();
        }
#endif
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

mainclient::Choice mainChoice() {
    const int bits = mainBits.load(std::memory_order_relaxed);
    if (bits < 0) return {};
    return {mainclient::Kind(bits & 3), bool(bits & 4)};
}

bool facetFeel() { return mainclient::facetFeel(mainChoice()); }

scheme::Choice schemeChoice() {
    const long long bits = schemeBits.load(std::memory_order_relaxed);
    if (bits < 0) return {};
    return {std::clamp(int(bits & 15), 0, scheme::count), bool(bits & 16), bool(bits & 32), unsigned(bits >> 8) & 0xFFFFFF};
}

void chooseScheme(scheme::Choice c) {
    schemeUnsaved.store(true);
    schemeBits.store(bitsOf(c));
}

std::optional<video::Choice> gameVideo() { return choiceOf(gameBits.load(std::memory_order_relaxed)); }

void chooseVideo(video::Choice c) {
    std::scoped_lock g(videoLock);
    applyVideo(c);
    videoUnsaved = true;
}

}
