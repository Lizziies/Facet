#include "Lang.hpp"
#include "Paths.hpp"

#include <windows.h>

#include <atomic>
#include <fstream>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace i18n {

static std::vector<std::span<const Entry>>& tables() {
    static std::vector<std::span<const Entry>> list;
    return list;
}

Table::Table(std::span<const Entry> entries) { tables().push_back(entries); }

static std::unordered_map<std::string_view, const char*> germanOf;
static std::once_flag built;
static std::atomic<bool> isGerman{false};
static std::mutex fileLock;
static std::filesystem::file_time_type seen{};
static bool hadFile = false;

static std::filesystem::path file() { return paths::root() / L"lang.txt"; }

static void readLocked() {
    std::error_code ec;
    auto stamp = std::filesystem::last_write_time(file(), ec);
    if (ec) {
        isGerman = false;
        hadFile = false;
        seen = {};
        return;
    }
    hadFile = true;
    seen = stamp;
    std::string code;
    std::ifstream(file()) >> code;
    isGerman = code == "de";
}

static void build() {
    std::call_once(built, [] {
        for (auto table : tables())
            for (auto& e : table) germanOf.emplace(e.en, e.de);
        std::scoped_lock g(fileLock);
        readLocked();
    });
}

bool german() {
    build();
    return isGerman.load(std::memory_order_relaxed);
}

void setGerman(bool on) {
    build();
    std::scoped_lock g(fileLock);
    isGerman = on;
    std::ofstream(file(), std::ios::trunc) << (on ? "de" : "en");
    std::error_code ec;
    seen = std::filesystem::last_write_time(file(), ec);
    hadFile = !ec;
}

void tick() {
    static ULONGLONG last = 0;
    ULONGLONG now = GetTickCount64();
    if (now - last < 1000) return;
    last = now;
    build();
    std::scoped_lock g(fileLock);
    std::error_code ec;
    auto stamp = std::filesystem::last_write_time(file(), ec);
    if (ec) {
        if (hadFile) readLocked();
        return;
    }
    if (!hadFile || stamp != seen) readLocked();
}

const char* tr(const char* en) {
    if (!en) return "";
    if (!german()) return en;
    auto it = germanOf.find(en);
    return it == germanOf.end() ? en : it->second;
}

}
