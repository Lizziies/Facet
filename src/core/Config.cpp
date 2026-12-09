#include "Config.hpp"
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
static ULONGLONG dirtySince = 0;
static uint64_t dirtyGen = 0;

static std::filesystem::path file() { return paths::root() / L"config.json"; }

void load() {
    std::ifstream in(file());
    if (!in) return;
    auto j = nlohmann::json::parse(in, nullptr, false);
    if (j.is_object()) data = std::move(j);
    else logger::warn("config.json is broken, starting with defaults");
}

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
        text = dirty && !pendingText.empty() ? pendingText : data.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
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

// Snapshots the JSON string on the caller's thread so tick() can perform disk I/O off the render thread safely.
void touch() {
    std::string snap = data.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
    std::scoped_lock g(writeLock);
    if (!dirty) dirtySince = GetTickCount64();
    pendingText = std::move(snap);
    dirty = true;
    dirtyGen++;
}

void tick() {
    std::string text;
    uint64_t gen = 0;
    {
        std::scoped_lock g(writeLock);
        if (!dirty || GetTickCount64() - dirtySince <= 1000) return;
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
