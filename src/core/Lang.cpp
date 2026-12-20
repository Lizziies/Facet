#include "Lang.hpp"
#include "Paths.hpp"

#include <json.hpp>

#include <windows.h>

#include <atomic>
#include <fstream>
#include <memory>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

// Embedded by CMake from lang/translations.json (facetBundledLangs in BundledLangs.cpp).
extern const char* facetBundledLangs;

namespace i18n {

using Map = std::unordered_map<std::string_view, const char*>;

static std::vector<std::span<const Entry>>& tables() {
    static std::vector<std::span<const Entry>> list;
    return list;
}

Table::Table(std::span<const Entry> entries) { tables().push_back(entries); }

static Map germanOf;
static nlohmann::json doc;
static std::once_flag built;
static std::mutex fileLock;
static std::mutex applyLock;
static std::filesystem::file_time_type seen{};
static bool hadFile = false;
// a switch on the Info page, written by tick() on Facet's worker
static std::atomic<int> unsaved{-1};
static std::atomic<int> chosenCode{int(locale::Code::Auto)};
static std::atomic<int> activeCode{int(locale::Code::En)};
static std::atomic<int> detectedCode{int(locale::Code::En)};
static std::atomic<std::shared_ptr<const Map>> active{std::make_shared<Map>()};

static std::filesystem::path file() { return paths::root() / L"lang.txt"; }

static std::shared_ptr<const Map> buildMap(locale::Code lang) {
    auto m = std::make_shared<Map>();
    if (lang == locale::Code::En) return m;
    if (lang == locale::Code::De) {
        for (auto table : tables())
            for (const auto& e : table) m->emplace(e.en, e.de);
    }
    try {
        auto it = doc.find(locale::id(lang));
        if (it != doc.end() && it->is_object()) {
            for (auto& [key, val] : it->items()) {
                if (!val.is_string()) continue;
                (*m)[std::string_view(key)] = val.get_ref<const std::string&>().c_str();
            }
        }
    } catch (...) {
    }
    return m;
}

static locale::Code readFileCode(const std::filesystem::path& p) {
    std::ifstream in(p);
    std::string code;
    in >> code;
    return locale::parseSetting(code);
}

// swaps the flat table when the language changes; only Facet's boot thread and worker may detect, because
// Auto reads options.txt and the menu thread never touches a file
static void refresh(bool detect) {
    std::scoped_lock g(applyLock);
    const locale::Code pick = locale::Code(chosenCode.load(std::memory_order_relaxed));
    locale::Code lang = pick;
    if (pick == locale::Code::Auto) {
        if (detect) detectedCode.store(int(locale::detect()), std::memory_order_relaxed);
        lang = locale::Code(detectedCode.load(std::memory_order_relaxed));
    } else {
        lang = locale::resolve(pick);
    }
    if (int(lang) == activeCode.load(std::memory_order_relaxed) && active.load()) return;
    active.store(buildMap(lang), std::memory_order_release);
    activeCode.store(int(lang), std::memory_order_release);
}

static void build() {
    std::call_once(built, [] {
        for (auto table : tables())
            for (const auto& e : table) germanOf.emplace(e.en, e.de);
        try {
            doc = nlohmann::json::parse(facetBundledLangs ? facetBundledLangs : "{}");
        } catch (...) {
            doc = nlohmann::json::object();
        }
        {
            std::scoped_lock g(fileLock);
            std::error_code ec;
            auto p = file();
            auto stamp = std::filesystem::last_write_time(p, ec);
            if (ec) {
                hadFile = false;
                seen = {};
                chosenCode.store(int(locale::Code::Auto), std::memory_order_relaxed);
            } else {
                hadFile = true;
                seen = stamp;
                chosenCode.store(int(readFileCode(p)), std::memory_order_relaxed);
            }
        }
        refresh(true);
    });
}

bool german() {
    build();
    return locale::Code(activeCode.load(std::memory_order_relaxed)) == locale::Code::De;
}

void setGerman(bool on) { setLanguage(on ? locale::Code::De : locale::Code::En); }

locale::Code current() {
    build();
    return locale::Code(activeCode.load(std::memory_order_relaxed));
}

locale::Code chosen() {
    build();
    return locale::Code(chosenCode.load(std::memory_order_relaxed));
}

bool autoMode() { return chosen() == locale::Code::Auto; }

locale::Code detected() {
    build();
    return locale::Code(detectedCode.load(std::memory_order_relaxed));
}

void setLanguage(locale::Code picked) {
    build();
    if (int(picked) < int(locale::Code::Auto) || int(picked) >= int(locale::Code::Count)) picked = locale::Code::Auto;
    unsaved.store(int(picked), std::memory_order_relaxed);
    chosenCode.store(int(picked), std::memory_order_relaxed);
    refresh(false);
}

void tick() {
    static ULONGLONG last = 0;
    ULONGLONG now = GetTickCount64();
    if (now - last < 1000) return;
    last = now;
    build();
    static ULONGLONG lastDetect = 0;
    bool reload = false;
    {
        std::scoped_lock g(fileLock);
        std::error_code ec;
        if (const int pick = unsaved.exchange(-1, std::memory_order_relaxed); pick >= 0) {
            auto p = file();
            std::filesystem::create_directories(p.parent_path(), ec);
            std::ofstream out(p, std::ios::trunc);
            out << locale::settingText(locale::Code(pick));
            seen = std::filesystem::last_write_time(p, ec);
            hadFile = !ec;
            if (pick == int(locale::Code::Auto)) lastDetect = 0;
            return;
        }
        if (unsaved.load(std::memory_order_relaxed) >= 0) return;
        auto p = file();
        auto stamp = std::filesystem::last_write_time(p, ec);
        if (ec) {
            if (hadFile) {
                hadFile = false;
                seen = {};
                chosenCode.store(int(locale::Code::Auto), std::memory_order_relaxed);
                reload = true;
            }
        } else if (!hadFile || stamp != seen) {
            hadFile = true;
            seen = stamp;
            chosenCode.store(int(readFileCode(p)), std::memory_order_relaxed);
            reload = true;
        }
    }
    // while on Auto also follow a language change made in Minecraft, read every 5 s
    const bool autoPick = chosenCode.load(std::memory_order_relaxed) == int(locale::Code::Auto);
    const bool detect = autoPick && (reload || now - lastDetect >= 5000);
    if (detect) lastDetect = now;
    if (reload || detect) refresh(detect);
}

const char* tr(const char* en) {
    if (!en) return "";
    build();
    auto m = active.load(std::memory_order_acquire);
    if (!m || m->empty()) return en;
    auto it = m->find(en);
    return it == m->end() ? en : it->second;
}

}
