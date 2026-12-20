#include "Config.hpp"
#include "Files.hpp"
#include "Log.hpp"
#include "Paths.hpp"

#include <windows.h>

#include <fstream>
#include <mutex>
#include <utility>

namespace config {

static nlohmann::json data = nlohmann::json::object();
static std::mutex writeLock;
static std::string pendingText;
static bool dirty = false;
static bool needsSnap = false;
static ULONGLONG dirtySince = 0;
static ULONGLONG lastSnapAt = 0;
static uint64_t dirtyGen = 0;
static bool fromFile = false;

static std::filesystem::path file() { return paths::root() / L"config.json"; }

void load() {
    std::ifstream in(file());
    if (in) {
        auto j = nlohmann::json::parse(in, nullptr, false);
        if (j.is_object()) {
            data = std::move(j);
            fromFile = true;
            in.close();
            std::error_code ec;
#ifdef FACET_VERSION
            auto initial = file();
            initial += ".before-" FACET_VERSION;
            files::copy(file(), initial, false, ec);
            if (ec) logger::warn("config: could not save pre-update settings");
#endif
            // copied aside first, so a copy that fails half way leaves the last good snapshot as it was
            auto backup = file();
            backup += L".last-good";
            auto staged = backup;
            staged += L".tmp";
            if (!files::copy(file(), staged, true, ec) || !files::replace(staged, backup, ec)) {
                logger::warn("config: could not refresh last good snapshot ({})", ec.value());
                std::error_code ignored;
                std::filesystem::remove(staged, ignored);
            }
            return;
        }
        logger::warn("config: invalid settings file");
    }
    auto backup = file();
    backup += L".last-good";
    std::ifstream previous(backup);
    if (!previous) return;
    auto restored = nlohmann::json::parse(previous, nullptr, false);
    if (restored.is_object()) {
        data = std::move(restored);
        fromFile = true;
        logger::info("config: recovered last good settings");
    }
}

bool existed() { return fromFile; }

static bool writeText(const std::string& text) {
    auto tmp = file();
    tmp += L".tmp";
    std::ofstream out(tmp, std::ios::trunc | std::ios::binary);
    out << text;
    out.close();
    std::error_code ec;
    if (out) std::filesystem::rename(tmp, file(), ec);
    if (!out || ec) {
        static bool told = false;
        if (!std::exchange(told, true)) logger::warn("config.json could not be written");
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

// A failed write must never replace a good config.json, so the temp file only moves once it is complete.
// Called on teardown after render/hook threads have drained.
void save() {
    std::string text;
    uint64_t gen = 0;
    {
        std::scoped_lock g(writeLock);
        text = (!needsSnap && dirty && !pendingText.empty())
                   ? pendingText
                   : data.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
        needsSnap = false;
        gen = dirtyGen;
    }
    if (!writeText(text)) {
        std::scoped_lock g(writeLock);
        dirtySince = GetTickCount64();
        return;
    }
    std::scoped_lock g(writeLock);
    if (dirtyGen == gen) {
        dirty = false;
        pendingText.clear();
    }
}

// Debounces JSON serialization during rapid drags; flushSnapshot() drains pending snapshots at ~4 Hz on the UI thread.
void touch() {
    const ULONGLONG now = GetTickCount64();
    bool snapNow = false;
    {
        std::scoped_lock g(writeLock);
        if (!dirty) dirtySince = now;
        dirty = true;
        needsSnap = true;
        dirtyGen++;
        snapNow = now - lastSnapAt >= 250;
        if (snapNow) lastSnapAt = now;
    }
    if (!snapNow) return;
    std::string snap = data.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
    std::scoped_lock g(writeLock);
    pendingText = std::move(snap);
    needsSnap = false;
}

void flushSnapshot(bool force) {
    const ULONGLONG now = GetTickCount64();
    {
        std::scoped_lock g(writeLock);
        if (!needsSnap || (!force && now - lastSnapAt < 250)) return;
        lastSnapAt = now;
    }
    std::string snap = data.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
    std::scoped_lock g(writeLock);
    pendingText = std::move(snap);
    needsSnap = false;
}

void tick() {
    std::string text;
    uint64_t gen = 0;
    {
        std::scoped_lock g(writeLock);
        if (!dirty || needsSnap || pendingText.empty() || GetTickCount64() - dirtySince <= 1000) return;
        text = pendingText;
        gen = dirtyGen;
    }
    if (!writeText(text)) {
        std::scoped_lock g(writeLock);
        dirtySince = GetTickCount64();
        return;
    }
    std::scoped_lock g(writeLock);
    if (dirtyGen == gen) {
        dirty = false;
        pendingText.clear();
    }
}

nlohmann::json& root() { return data; }

nlohmann::json& module(const std::string& name) {
    auto& all = data["modules"];
    if (!all.is_object()) all = nlohmann::json::object();
    auto& m = all[name];
    if (!m.is_object()) m = nlohmann::json::object();
    return m;
}

}
