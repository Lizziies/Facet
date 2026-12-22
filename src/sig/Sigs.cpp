#include "Sigs.hpp"
#include "Scanner.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"

#include <windows.h>
#include <json.hpp>

#include <atomic>
#include <charconv>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <sstream>
#include <vector>

extern const char* facetBundledSigs;

namespace sigs {

static std::mutex lock;
// immutable once load() sets ready; lookups are lock-free and allocation-free on every game/render frame
static std::map<std::string, uintptr_t, std::less<>> addresses;
static std::map<std::string, int, std::less<>> offsets;
static std::atomic<bool> ready{false};
static std::atomic<bool> exactMatch{false};
static Stats current;
static std::vector<Result> scanned;

static std::vector<int> parts(const std::string& v) {
    std::vector<int> out;
    if (v.empty()) return out;
    std::stringstream ss(v);
    std::string p;
    while (std::getline(ss, p, '.')) {
        if (p.empty()) return {};
        int n = 0;
        auto r = std::from_chars(p.data(), p.data() + p.size(), n);
        if (r.ec != std::errc{} || r.ptr != p.data() + p.size() || n < 0) return {};
        out.push_back(n);
    }
    return out;
}

static std::wstring moduleFilePath() {
    std::vector<wchar_t> buf(512, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), DWORD(buf.size()));
        if (n == 0) return {};
        if (n < buf.size() - 1 || buf.size() >= 32768) return std::wstring(buf.data(), n);
        buf.resize(buf.size() * 2, L'\0');
    }
}

static std::string gameVersion() {
    std::wstring exe = moduleFilePath();
    if (exe.empty()) return {};
    DWORD handle = 0;
    DWORD size = GetFileVersionInfoSizeW(exe.c_str(), &handle);
    if (!size) return {};
    std::vector<BYTE> data(size);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT len = 0;
    if (!GetFileVersionInfoW(exe.c_str(), 0, size, data.data()) ||
        !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &len) || !info || len < sizeof(VS_FIXEDFILEINFO))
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
    if (want.empty()) return {};
    std::string best;
    std::vector<int> bestV;
    for (auto& [v, entry] : versions.items()) {
        if (!entry.is_object()) continue;
        auto pv = parts(v);
        if (pv.empty()) continue;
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

    std::map<std::string, uintptr_t, std::less<>> found;
    std::map<std::string, int, std::less<>> offs;
    std::vector<Result> res;
    int total = 0;
    if (!version.empty()) {
        auto& entry = versions[version];
        // kept in locals: a range-for over items() of a temporary json reads freed memory before C++23
        auto offsetList = entry.value("offsets", nlohmann::json::object());
        auto sigList = entry.value("sigs", nlohmann::json::object());
        if (!offsetList.is_object()) offsetList = nlohmann::json::object();
        if (!sigList.is_object()) sigList = nlohmann::json::object();
        for (auto& [name, v] : offsetList.items())
            if (v.is_number_integer() && v.get<int64_t>() >= -1 && v.get<int64_t>() < 0x40000000) offs[name] = int(v.get<int64_t>());
        uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        auto regions = scanner::codeRegions(base);
#ifdef FACET_BASELINE
        sigList = nlohmann::json::object();
#endif
        for (auto& [name, v] : sigList.items()) {
            total++;
            auto p = v.is_string() ? scanner::parse(v.get<std::string>()) : std::nullopt;
            if (!p) {
                logger::warn("sig {}: bad pattern", name);
                res.push_back({name, -1, 0});
                continue;
            }
            auto hits = scanner::find(*p, regions, 2);
            res.push_back({name, int(hits.size()), hits.size() == 1 ? hits[0] - base : 0});
            if (hits.size() != 1) {
                logger::warn("sig {}: {} hits", name, hits.size());
                continue;
            }
            found[name] = hits[0];
            logger::info("sig {}: ok at +0x{:X}", name, hits[0] - base);
        }
    }

    {
        std::scoped_lock g(lock);
        addresses = std::move(found);
        offsets = std::move(offs);
        current = {game, version, int(addresses.size()), total};
        scanned = std::move(res);
    }
    exactMatch.store(!game.empty() && game == version, std::memory_order_release);
    ready.store(true, std::memory_order_release);
}

uintptr_t address(std::string_view name) {
    if (!ready.load(std::memory_order_acquire)) return 0;
    auto it = addresses.find(name);
    return it == addresses.end() ? 0 : it->second;
}

int offset(std::string_view name, int fallback) {
    if (!ready.load(std::memory_order_acquire)) return fallback;
    auto it = offsets.find(name);
    return it == offsets.end() ? fallback : it->second;
}

Stats stats() {
    std::scoped_lock g(lock);
    return current;
}

bool exact() { return ready.load(std::memory_order_acquire) && exactMatch.load(std::memory_order_relaxed); }

std::vector<Result> results() {
    std::scoped_lock g(lock);
    return scanned;
}

}
