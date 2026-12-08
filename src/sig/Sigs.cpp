#include "Sigs.hpp"
#include "Scanner.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"

#include <windows.h>
#include <json.hpp>

#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <vector>

extern const char* facetBundledSigs;

namespace sigs {

static std::mutex lock;
static std::map<std::string, uintptr_t> addresses;
static std::map<std::string, int> offsets;
static Stats current;

static std::vector<int> parts(const std::string& v) {
    std::vector<int> out;
    std::stringstream ss(v);
    std::string p;
    while (std::getline(ss, p, '.')) out.push_back(std::atoi(p.c_str()));
    return out;
}

static std::string gameVersion() {
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    DWORD handle = 0;
    DWORD size = GetFileVersionInfoSizeW(exe, &handle);
    if (!size) return {};
    std::vector<BYTE> data(size);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT len = 0;
    if (!GetFileVersionInfoW(exe, 0, size, data.data()) || !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &len) || !info)
        return {};
    return std::format("{}.{}.{}", HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS), HIWORD(info->dwFileVersionLS));
}

static nlohmann::json database() {
    std::ifstream in(paths::root() / L"sigs.json");
    if (in) {
        auto j = nlohmann::json::parse(in, nullptr, false);
        if (j.is_object()) {
            logger::info("sigs: using sigs.json from the Facet folder");
            return j;
        }
        logger::warn("sigs: sigs.json in the Facet folder is broken, using the built-in one");
    }
    return nlohmann::json::parse(facetBundledSigs, nullptr, false);
}

static std::string pick(const nlohmann::json& versions, const std::string& game) {
    if (versions.contains(game) && versions[game].is_object()) return game;
    auto want = parts(game);
    std::string best;
    std::vector<int> bestV;
    for (auto& [v, entry] : versions.items()) {
        if (!entry.is_object()) continue;
        auto pv = parts(v);
        if (pv <= want && pv > bestV) {
            best = v;
            bestV = pv;
        }
    }
    return best;
}

void load() {
    std::string game = gameVersion();
    auto db = database();
    auto versions = db.is_object() ? db.value("versions", nlohmann::json::object()) : nlohmann::json::object();
    if (!versions.is_object()) versions = nlohmann::json::object();
    std::string version = pick(versions, game);
    logger::info("minecraft {}, signatures for {}", game.empty() ? "unknown" : game, version.empty() ? "nothing" : version);

    std::map<std::string, uintptr_t> found;
    std::map<std::string, int> offs;
    int total = 0;
    if (!version.empty()) {
        auto& entry = versions[version];
        // kept in locals: a range-for over items() of a temporary json reads freed memory before C++23
        auto offsetList = entry.value("offsets", nlohmann::json::object());
        auto sigList = entry.value("sigs", nlohmann::json::object());
        if (!offsetList.is_object()) offsetList = nlohmann::json::object();
        if (!sigList.is_object()) sigList = nlohmann::json::object();
        for (auto& [name, v] : offsetList.items())
            if (v.is_number_integer() && v.get<int64_t>() >= -1 && v.get<int64_t>() < 0x10000000) offs[name] = int(v.get<int64_t>());
        uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        auto regions = scanner::codeRegions(base);
        for (auto& [name, v] : sigList.items()) {
            total++;
            auto p = v.is_string() ? scanner::parse(v.get<std::string>()) : std::nullopt;
            if (!p) {
                logger::warn("sig {}: bad pattern", name);
                continue;
            }
            auto hits = scanner::find(*p, regions, 2);
            if (hits.size() != 1) {
                logger::warn("sig {}: {} hits", name, hits.size());
                continue;
            }
            found[name] = hits[0];
            logger::info("sig {}: ok at +0x{:X}", name, hits[0] - base);
        }
    }

    std::scoped_lock g(lock);
    addresses = std::move(found);
    offsets = std::move(offs);
    current = {game, version, int(addresses.size()), total};
}

uintptr_t address(const std::string& name) {
    std::scoped_lock g(lock);
    auto it = addresses.find(name);
    return it == addresses.end() ? 0 : it->second;
}

int offset(const std::string& name, int fallback) {
    std::scoped_lock g(lock);
    auto it = offsets.find(name);
    return it == offsets.end() ? fallback : it->second;
}

Stats stats() {
    std::scoped_lock g(lock);
    return current;
}

}
