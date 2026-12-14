#include "Worker.hpp"
#include "Inject.hpp"
#include "Log.hpp"
#include "Update.hpp"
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
bool videoDue = false;
int restoresSeen = 0;

// two clients loading at the same moment can crash the game, so Facet goes in last: a few seconds after the window
// shows up, once no other client is on its way in and no dll has been loaded for a while
constexpr std::chrono::seconds settle{4};
constexpr std::chrono::seconds quiet{3};
// a launcher that is open but never injects must not hold Facet back for good
constexpr std::chrono::seconds patience{25};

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
    DWORD windowPid = 0;
    clock_::time_point windowSince{}, waitSince{}, modulesSince{};
    size_t modulesSeen = 0;
    std::unique_lock guard(lock);
    while (!quit) {
        guard.unlock();
        auto game = inject::scan();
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
                guard.unlock();
                // the file and not a copy, because Facet's menu in the game writes it as well
                if (auto chosen = video::load(root)) applyVideo(*chosen);
                guard.lock();
                if (quit) break;
            }
        }
        current.game = game.has_value();
        current.window = game && game->window;
        current.version = game ? game->version : "";
        if (known) current.clients = game ? game->clients : std::vector<std::string>{};
        if (known || game->facet) current.facet = game && game->facet;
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
            windowSince = clock_::now();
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
        std::string pending = game ? game->pending : "";
        bool accessDenied = game && game->accessDenied;
        bool settled = pid && (known || accessDenied) && !current.facet && (accessDenied || now - windowSince >= settle);
        auto left = patience - (now - std::max(windowSince, waitSince));
        bool calm = accessDenied || (now - modulesSince >= quiet && pending.empty());
        bool ready = settled && (calm || left <= clock_::duration::zero());
        bool waiting = wanted && settled && !ready && !pending.empty();
        current.waitFor = waiting ? pending : "";
        current.waitLeft = waiting ? int(std::chrono::ceil<std::chrono::seconds>(left).count()) : 0;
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
                    guard.unlock();
                    DWORD acl = inject::grant(dllPath);
                    auto result = inject::load(pid, dllPath);
                    guard.lock();
                    if (result == inject::Result::ok) {
                        current.phase = Phase::done;
                        current.facet = true;
                        current.injections++;
                    } else {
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
