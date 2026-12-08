#include "Config.hpp"
#include "Log.hpp"
#include "Paths.hpp"

#include <windows.h>

#include <fstream>
#include <utility>

namespace config {

static nlohmann::json data = nlohmann::json::object();
static bool dirty = false;
static ULONGLONG dirtySince = 0;

static std::filesystem::path file() { return paths::root() / L"config.json"; }

void load() {
    std::ifstream in(file());
    if (!in) return;
    auto j = nlohmann::json::parse(in, nullptr, false);
    if (j.is_object()) data = std::move(j);
    else logger::warn("config.json is broken, starting with defaults");
}

// A failed write must never replace a good config.json, so the temp file only moves once it is complete.
void save() {
    auto tmp = file();
    tmp += L".tmp";
    std::ofstream out(tmp, std::ios::trunc | std::ios::binary);
    out << data.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
    out.close();
    std::error_code ec;
    if (out) std::filesystem::rename(tmp, file(), ec);
    if (!out || ec) {
        static bool told = false;
        if (!std::exchange(told, true)) logger::warn("config.json could not be written");
        std::filesystem::remove(tmp, ec);
        dirtySince = GetTickCount64();
        return;
    }
    dirty = false;
}

void touch() {
    if (!dirty) dirtySince = GetTickCount64();
    dirty = true;
}

void tick() {
    if (dirty && GetTickCount64() - dirtySince > 1000) save();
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
