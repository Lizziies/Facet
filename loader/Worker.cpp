#include "Worker.hpp"
#include "Inject.hpp"
#include "Loading.hpp"
#include "Log.hpp"
#include "Update.hpp"
#include "Usage.hpp"
#include "core/Prefs.hpp"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <format>
#include <mutex>
#include <thread>
#include <utility>

namespace fs = std::filesystem;
using clock_ = std::chrono::steady_clock;

namespace worker {

namespace {

std::mutex lock;
std::condition_variable wake;
std::thread thread;
Status current;
fs::path dllPath, root;
bool quit = false;
bool armed = false;
bool autoInject = false;
bool updatePending = false;
DWORD autoDone = 0;
// the game's process while its window is up
DWORD gamePid = 0;
bool videoDue = false;
int restoresSeen = 0;
mainclient::Choice mainChoice;

// two clients loading at the same moment can crash the game, so Facet goes in last: once the game has reached its main
// menu and gone quiet (loading::Watch), no other client is on its way in and no dll has been loaded for a while
constexpr std::chrono::seconds quiet{3};
// the splash screen comes before the packs are read and can look quiet
constexpr std::chrono::seconds loadMin{8};
// a game that never goes quiet counts as loaded this long after it started
constexpr std::chrono::seconds loadLimit{120};
// a launcher that is open but never injects must not hold Facet back for good
constexpr std::chrono::seconds patience{25};
// a main client that never says it has set itself up counts as ready after this long in the game
constexpr std::chrono::seconds setupLimit{20};

bool has(const std::vector<std::string>& list, const std::string& name) { return std::ranges::find(list, name) != list.end(); }

void applyVideo(video::Choice c) {
    int files = video::apply(c);
    if (files < 0) {
        loaderlog::warn("video: options files could not be updated");
        return;
    }
    loaderlog::info(std::format("video: vsync {}, improved input response {}, {} options files updated", c.vsync ? "on" : "off",
                                c.inputResponse ? "on" : "off", files));
}

void run() {
    DWORD windowPid = 0, mainLogged = 0;
    const auto start = clock_::now();
    clock_::time_point windowSince{}, waitSince{}, modulesSince{}, mainSince{}, loadedAt{}, loadLogged{};
    loading::Watch load;
    bool loaded = false;
    size_t modulesSeen = 0;
    std::vector<std::string> starting;
    std::unique_lock guard(lock);
    while (!quit) {
        guard.unlock();
        auto game = inject::scan();
        auto activity = game && game->window && !loaded ? inject::activity(game->pid) : std::nullopt;
        guard.lock();
        if (quit) break;

        bool known = !game || !game->unknown;
        // a restarted game can get the old pid back
        if (!game) autoDone = 0;
        // the game writes its own VSync values back, so the choice goes into options.txt again after every session
        if (game) videoDue = true;
        // only while the game is closed: inside it Facet's dll does this, and the game must not read half a restore
        if (!game) {
            guard.unlock();
            prefs::tick(false);
            int restores = prefs::status().restored;
            guard.lock();
            if (quit) break;
            // a restored copy can be older than the choice
            if (std::exchange(restoresSeen, restores) != restores) videoDue = true;
            if (videoDue && !root.empty()) {
                videoDue = false;
                current.videoPending = false;
                // with the main client in charge of VSync, options.txt keeps what that client and the game wrote
                bool own = mainclient::facetFeel(mainChoice);
                guard.unlock();
                // the file and not a copy, because Facet's menu in the game writes it as well
                if (own)
                    if (auto chosen = video::load(root)) applyVideo(*chosen);
                guard.lock();
                if (quit) break;
            }
        }
        current.game = game.has_value();
        current.window = game && game->window;
        current.version = game ? game->version : "";
        if (known) {
            current.clients = game ? game->clients : std::vector<std::string>{};
            starting = game ? game->starting : std::vector<std::string>{};
        }
        if (known || game->facet) current.facet = game && game->facet;
        if (current.facet) usage::inGame();
        if (current.phase == Phase::done && !current.facet) current.phase = Phase::idle;
        if (current.facet && current.phase != Phase::injecting && current.phase != Phase::done) {
            // a load that outlived the 10 s wait still counts
            if (current.phase == Phase::failed) current.injections++;
            current.phase = Phase::done;
            armed = false;
        }

        DWORD pid = current.window ? game->pid : 0;
        if (pid != windowPid) {
            windowPid = pid;
            gamePid = pid;
            windowSince = clock_::now();
            load.reset();
            loaded = false;
            if (current.phase == Phase::failed) current.phase = Phase::idle;
        }

        auto now = clock_::now();
        if (game && !game->unknown && game->modules != modulesSeen) {
            modulesSeen = game->modules;
            modulesSince = now;
        }
        current.updatePending = updatePending;
        if (updatePending) armed = false;
        bool wantAuto = autoInject && !updatePending && pid && autoDone != pid;
        bool wanted = !updatePending && (armed || wantAuto);
        if (!wanted) waitSince = {};
        else if (waitSince == clock_::time_point{}) waitSince = now;

        if (pid && !loaded) {
            if (activity) load.add({std::chrono::duration<double>(now - start).count(), activity->io, activity->cpu, activity->committed});
            auto age = activity ? std::chrono::seconds(activity->age / 10'000'000) : std::chrono::duration_cast<std::chrono::seconds>(now - windowSince);
            bool calm = age >= loadMin && load.calm();
            if (calm || age >= loadLimit) {
                loaded = true;
                loadedAt = now;
                if (calm) loaderlog::info(std::format("game: main menu reached {} s after the start, quiet for {} s", age.count(), int(loading::Watch::span)));
                else loaderlog::info(std::format("game: running for {} s, counted as loaded", age.count()));
            } else if (wanted && !current.facet && activity && now - loadLogged >= std::chrono::seconds(2)) {
                loadLogged = now;
                auto r = load.rates();
                loaderlog::info(std::format("game: loading for {} s, io {:.1f} MB/s, {:.1f} cores, committed {:.0f} MB ({:+.0f} MB/s)", age.count(), r.ioMBs,
                                            r.cores, r.committedMB, r.growthMBs));
            }
        }
        current.loading = pid && !loaded && !current.facet;
        // Facet waits only for the main client picked in the loader and for a client whose dll is already in the game
        // but still setting itself up. A launcher in the tray (Flarial's stays there) or a proxy dll says nothing about
        // this game, so with None Facet waits only for the main menu.
        std::string pending = starting.empty() ? "" : starting.front();
        bool accessDenied = game && game->accessDenied;

        // the main client is in once its dll is there and it has set itself up (Flarial says so through a window)
        std::string mainName = mainclient::name(mainChoice.main);
        bool mainSeen = game && !mainName.empty() && has(current.clients, mainName);
        if (!mainSeen) mainSince = {};
        else if (mainSince == clock_::time_point{}) mainSince = now;
        bool mainIn = mainSeen && (!has(starting, mainName) || now - mainSince >= setupLimit);
        current.main = mainName;
        current.mainIn = mainIn;
        if (mainIn && mainLogged != pid) {
            mainLogged = pid;
            loaderlog::info(std::format("main client: {} is in the game", mainName));
        }
        bool needMain = !mainName.empty() && !mainIn && !accessDenied;
        if (needMain) pending = mainName;

        bool settled = pid && (known || accessDenied) && !current.facet && (accessDenied || loaded);
        auto left = patience - (now - std::max(loadedAt, waitSince));
        bool calm = accessDenied || (now - modulesSince >= quiet && pending.empty());
        // an automatic load waits for the main client for as long as it takes; a click gives it the usual patience
        bool patient = needMain && !armed;
        bool ready = settled && (calm || (!patient && left <= clock_::duration::zero()));
        bool waiting = wanted && settled && !ready && !pending.empty();
        current.waitFor = waiting ? pending : "";
        current.waitLeft = waiting && !patient ? int(std::chrono::ceil<std::chrono::seconds>(left).count()) : 0;
        if (wanted && ready) {
            armed = false;
            current.error.clear();
            current.aclFailed = false;
            current.versionMismatch = false;
            guard.unlock();
            bool matched = update::versionsMatch(dllPath);
            if (!matched) {
                loaderlog::error("inject blocked: Facet.dll version does not match loader");
                guard.lock();
                autoDone = pid;
                current.phase = Phase::failed;
                current.versionMismatch = true;
                current.error = "Facet.dll version does not match the loader.";
            } else {
                guard.lock();
                if (updatePending || quit) {
                    current.phase = Phase::idle;
                } else {
                    autoDone = pid;
                    current.phase = Phase::injecting;
                    if (needMain) loaderlog::info(std::format("inject: {} is not in the game, loading on request", mainName));
                    guard.unlock();
                    DWORD acl = inject::grant(dllPath);
                    auto result = inject::load(pid, dllPath);
                    guard.lock();
                    auto after = std::chrono::duration_cast<std::chrono::seconds>(clock_::now() - loadedAt).count();
                    if (result == inject::Result::ok) {
                        loaderlog::info(std::format("inject: facet loaded {} s after the game was loaded", after));
                        current.phase = Phase::done;
                        current.facet = true;
                        current.injections++;
                    } else {
                        loaderlog::warn(std::format("inject: {}", inject::describe(result)));
                        current.phase = Phase::failed;
                        current.error = inject::describe(result);
                        if (acl != ERROR_SUCCESS && result == inject::Result::rejected) current.aclFailed = true;
                    }
                }
            }
        } else if (armed && current.phase != Phase::injecting) {
            current.phase = Phase::armed;
        } else if (updatePending && current.phase == Phase::armed) {
            current.phase = Phase::idle;
        }

        if (quit) break;
        wake.wait_for(guard, std::chrono::milliseconds(500));
    }
}

}

void start(const fs::path& dll, const fs::path& videoRoot) {
    dllPath = dll;
    root = videoRoot;
    videoDue = true;
    thread = std::thread(run);
}

void stop() {
    {
        std::lock_guard g(lock);
        quit = true;
    }
    wake.notify_all();
    if (thread.joinable()) thread.join();
}

Status status() {
    std::lock_guard g(lock);
    return current;
}

bool gameInFront() {
    DWORD pid = 0;
    {
        std::lock_guard g(lock);
        pid = gamePid;
    }
    DWORD front = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &front);
    return pid && front == pid;
}

void request() {
    {
        std::lock_guard g(lock);
        if (updatePending || current.phase == Phase::injecting || current.facet) return;
        armed = true;
        current.phase = Phase::armed;
        current.error.clear();
        current.aclFailed = false;
        current.versionMismatch = false;
    }
    wake.notify_all();
}

void cancel() {
    std::lock_guard g(lock);
    armed = false;
    if (current.phase == Phase::armed || current.phase == Phase::failed) current.phase = Phase::idle;
}

void setAuto(bool on) {
    {
        std::lock_guard g(lock);
        autoInject = on;
    }
    wake.notify_all();
}

void setMain(mainclient::Choice c) {
    {
        std::lock_guard g(lock);
        // handing VSync back to Facet brings the choice in video.ini back into options.txt
        if (!mainclient::facetFeel(mainChoice) && mainclient::facetFeel(c)) {
            videoDue = true;
            current.videoPending = current.game;
        }
        mainChoice = c;
        current.main = mainclient::name(c.main);
    }
    wake.notify_all();
}

void videoChanged() {
    {
        std::lock_guard g(lock);
        videoDue = true;
        current.videoPending = current.game;
    }
    wake.notify_all();
}

void setUpdatePending(bool on) {
    {
        std::lock_guard g(lock);
        updatePending = on;
        current.updatePending = on;
        if (on) {
            armed = false;
            if (current.phase == Phase::armed) current.phase = Phase::idle;
        }
    }
    wake.notify_all();
}

}
