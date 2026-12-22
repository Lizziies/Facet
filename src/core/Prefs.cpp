#include "Prefs.hpp"

#include <windows.h>
#include <shlobj.h>

#include <atomic>
#include <chrono>
#include <format>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace prefs {

namespace {

constexpr ULONGLONG every = 2000;
constexpr ULONGLONG rescanEvery = 30000;
// write times can be as coarse as a second, so a write right after a restore may keep the time it had; the file is
// read again now and then even when its time did not move
constexpr ULONGLONG rereadEvery = 10000;
// the game writes both files within a second or two when it resets, so a file only becomes the copy once it has
// stayed untouched for a minute and options.txt still looks like the player's at that point
constexpr auto settle = std::chrono::seconds(60);
// resets that came back this many times in a row, each time without one healthy run in between, are kept: then the
// settings themselves are the likely reason the game does not get going
constexpr int patience = 3;

const wchar_t* optionsName = L"options.txt";
const wchar_t* packsName = L"global_resource_packs.json";

struct Options {
    bool ok = false;
    int launches = -1;
    // tips the game counts down from 3 to 0 as they are shown; only a reset puts them back
    int tipsDone = 0;
};

struct Profile {
    std::wstring name;
    fs::path dir, store;
    fs::file_time_type seenOptions{}, seenPacks{};
    Options backup;
    bool hasBackup = false;
    int restores = 0;
    bool counted = false;
    bool warnedNoBackup = false;
    ULONGLONG nextRead = 0;
    int packs = -2;
};

std::mutex lock;
Sink info = nullptr, warn = nullptr;
fs::path storeRoot, offFile;
std::vector<Profile> profiles;
std::atomic<bool> on{true};
std::atomic<bool> keepAsked{false};
std::atomic<ULONGLONG> nextTick{0};
ULONGLONG nextScan = 0;
bool resetSeen = false;
Status state;

void say(Sink s, const std::string& text) {
    if (s) s(text);
}

std::string readAll(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

// temp file next to the target, then one rename, so the game never reads half a file
bool writeAll(const fs::path& p, const std::string& data) {
    struct Slow {
        ULONGLONG from = GetTickCount64();
        ~Slow() {
            if (auto ms = GetTickCount64() - from; ms >= 40) say(warn, std::format("settings guard: writing a file took {} ms", ms));
        }
    } slow;
    fs::path temp = p;
    temp += L".facet-tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(data.data(), std::streamsize(data.size()));
        if (!out) return false;
    }
    if (MoveFileExW(temp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    std::error_code ec;
    fs::remove(temp, ec);
    return false;
}

Options parse(const std::string& text) {
    Options o;
    int keys = 0;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto colon = line.find(':');
        if (colon == std::string::npos || colon == 0) continue;
        keys++;
        std::string_view key(line.data(), colon), value(line.data() + colon + 1, line.size() - colon - 1);
        if (key == "app_launched_count") o.launches = std::atoi(std::string(value).c_str());
        else if (key.starts_with("show_") && key.ends_with("_tip_times_remain") && value == "0") o.tipsDone++;
    }
    // a full options.txt has about 500 lines
    o.ok = keys >= 100 && o.launches >= 0;
    return o;
}

bool packsLookRight(const std::string& text) {
    auto first = text.find_first_not_of(" \t\r\n");
    auto last = text.find_last_not_of(" \t\r\n");
    return first != std::string::npos && text[first] == '[' && text[last] == ']';
}

bool reset(const Options& now, const Options& before) {
    if (!now.ok) return true;
    if (now.launches < before.launches) return true;
    return before.tipsDone >= 6 && now.tipsDone * 3 <= before.tipsDone;
}

fs::file_time_type stamp(const fs::path& p) {
    std::error_code ec;
    auto t = fs::last_write_time(p, ec);
    return ec ? fs::file_time_type{} : t;
}

bool settled(fs::file_time_type t) { return t != fs::file_time_type{} && fs::file_time_type::clock::now() - t >= settle; }

void saveState(const Profile& p) { writeAll(p.store / L"state.txt", std::format("restores={}\n", p.restores)); }

void loadProfile(Profile& p) {
    std::error_code ec;
    fs::create_directories(p.store, ec);
    std::string copy = readAll(p.store / optionsName);
    p.backup = parse(copy);
    p.hasBackup = p.backup.ok;
    std::string s = readAll(p.store / L"state.txt");
    if (s.starts_with("restores=")) p.restores = std::atoi(s.c_str() + 9);
}

fs::path usersOverride;

fs::path gameData() {
    if (!usersOverride.empty()) return usersOverride;
    PWSTR roaming = nullptr;
    fs::path dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) dir = fs::path(roaming) / L"Minecraft Bedrock" / L"Users";
    CoTaskMemFree(roaming);
    return dir;
}

// one profile per account folder (each signed-in account, plus Shared for before sign-in)
void rescan() {
    on = !fs::exists(offFile);
    fs::path root = gameData();
    std::error_code ec;
    if (root.empty() || !fs::is_directory(root, ec)) return;
    for (auto& entry : fs::directory_iterator(root, ec)) {
        fs::path dir = entry.path() / L"games" / L"com.mojang" / L"minecraftpe";
        if (!fs::exists(dir / optionsName, ec)) continue;
        std::wstring name = entry.path().filename().wstring();
        bool known = false;
        for (auto& p : profiles) known |= p.name == name;
        if (known) continue;
        Profile p;
        p.name = name;
        p.dir = dir;
        p.store = storeRoot / name;
        loadProfile(p);
        profiles.push_back(std::move(p));
        say(info, std::format("settings guard: watching profile {}{}", profiles.size(), profiles.back().hasBackup ? "" : ", no copy yet"));
    }
}

void takeCopy(Profile& p, int index, const std::string& options, const Options& parsed) {
    if (!writeAll(p.store / optionsName, options)) return;
    bool first = !p.hasBackup;
    p.backup = parsed;
    p.hasBackup = true;
    if (first) say(info, std::format("settings guard: first copy of profile {} taken", index));
}

void keep(Profile& p, int index) {
    std::string options = readAll(p.dir / optionsName);
    Options parsed = parse(options);
    if (!parsed.ok) return;
    takeCopy(p, index, options, parsed);
    std::string packs = readAll(p.dir / packsName);
    if (packsLookRight(packs)) writeAll(p.store / packsName, packs);
    p.seenOptions = stamp(p.dir / optionsName);
    p.seenPacks = stamp(p.dir / packsName);
    p.restores = 0;
    saveState(p);
}

bool restore(Profile& p) {
    std::string options = readAll(p.store / optionsName);
    if (!parse(options).ok || !writeAll(p.dir / optionsName, options)) return false;
    std::string packs = readAll(p.store / packsName);
    if (packsLookRight(packs)) writeAll(p.dir / packsName, packs);
    p.seenOptions = stamp(p.dir / optionsName);
    p.seenPacks = stamp(p.dir / packsName);
    return true;
}

// counts a restore towards the run of resets without a healthy run in between; false once that run is too long,
// and then the game's settings are kept
bool allowed(Profile& p, int index, bool inGame) {
    if (!p.hasBackup) {
        if (!std::exchange(p.warnedNoBackup, true)) say(warn, std::format("settings guard: profile {} looks reset, but there is no copy yet", index));
        return false;
    }
    if (inGame && p.counted) return true;
    if (p.restores >= patience) {
        say(warn, std::format("settings guard: profile {} was reset {} times in a row after a restore, keeping the game's settings", index, p.restores + 1));
        keep(p, index);
        state.gaveUp = true;
        return false;
    }
    p.restores++;
    p.counted = true;
    saveState(p);
    return true;
}

void restored(bool inGame) {
    resetSeen |= inGame;
    state.restored++;
    if (inGame) state.restartNeeded = true;
}

void onReset(Profile& p, int index, const Options& now, bool inGame) {
    if (!allowed(p, index, inGame) || !restore(p)) return;
    restored(inGame);
    say(info, std::format("settings guard: profile {} was reset (launch count {}, copy {}), restored{}", index, now.launches,
                          p.backup.launches, inGame ? " while the game runs" : ""));
}

int packCount(const std::string& text) {
    if (!packsLookRight(text)) return -1;
    int n = 0;
    for (size_t at = text.find("\"pack_id\""); at != std::string::npos; at = text.find("\"pack_id\"", at + 1)) n++;
    return n;
}

// a profile that never changed its packs has no list at all
std::string packWords(int n) { return n < 0 ? std::string("none") : std::format("{} packs", n); }

// The game sometimes drops only the global pack list, with options.txt untouched. An empty or broken list while the
// copy has packs is taken as such a reset; a player who really wants no packs keeps that with "Keep current settings".
void checkPacks(Profile& p, int index, bool inGame, bool due) {
    std::string packs = readAll(p.dir / packsName);
    std::string copy = readAll(p.store / packsName);
    int now = packCount(packs), had = packCount(copy);
    if (now != p.packs) say(info, std::format("settings guard: pack list of profile {}: {} (copy: {})", index, packWords(now), packWords(had)));
    p.packs = now;
    if (now <= 0 && had > 0) {
        if (!allowed(p, index, inGame) || !writeAll(p.dir / packsName, copy)) return;
        p.seenPacks = stamp(p.dir / packsName);
        p.packs = had;
        restored(inGame);
        say(info, std::format("settings guard: pack list of profile {} was emptied, restored{}", index, inGame ? " while the game runs" : ""));
        return;
    }
    if (due && now >= 0 && writeAll(p.store / packsName, packs)) p.seenPacks = stamp(p.dir / packsName);
}

void check(Profile& p, int index, bool inGame) {
    auto optionsTime = stamp(p.dir / optionsName);
    auto packsTime = stamp(p.dir / packsName);
    ULONGLONG tickNow = GetTickCount64();
    bool reread = tickNow >= p.nextRead;
    if (reread) p.nextRead = tickNow + rereadEvery;
    bool optionsMoved = optionsTime != p.seenOptions || (reread && p.hasBackup);
    bool packsMoved = packsTime != p.seenPacks || (reread && p.hasBackup);
    bool copyDue = !resetSeen && settled(optionsTime) && (optionsMoved || !p.hasBackup);
    bool packsDue = !resetSeen && settled(packsTime) && packsTime != p.seenPacks;
    if (!optionsMoved && !packsMoved && !copyDue) return;

    std::string options = readAll(p.dir / optionsName);
    Options now = parse(options);
    if (p.hasBackup && reset(now, p.backup)) return onReset(p, index, now, inGame);
    if (!now.ok) return;
    if (packsMoved) checkPacks(p, index, inGame, packsDue);
    if (copyDue) {
        takeCopy(p, index, options, now);
        p.seenOptions = optionsTime;
    }
}

void refreshStatus() {
    state.profiles = int(profiles.size());
    state.backupAge = -1;
    auto nowTime = fs::file_time_type::clock::now();
    for (auto& p : profiles) {
        if (!p.hasBackup) continue;
        auto t = stamp(p.store / optionsName);
        if (t == fs::file_time_type{}) continue;
        long long age = std::chrono::duration_cast<std::chrono::seconds>(nowTime - t).count();
        if (state.backupAge < 0 || age < state.backupAge) state.backupAge = age;
    }
}

}

void init(const fs::path& root, Sink infoSink, Sink warnSink, const fs::path& gameUsers) {
    if (root.empty()) return;
    std::lock_guard g(lock);
    usersOverride = gameUsers;
    info = infoSink;
    warn = warnSink;
    storeRoot = root / L"settings";
    offFile = storeRoot / L"off";
    std::error_code ec;
    fs::create_directories(storeRoot, ec);
    on = !fs::exists(offFile, ec);
}

void tick(bool inGame) {
    ULONGLONG now = GetTickCount64();
    if (now < nextTick) return;
    nextTick = now + every;
    std::lock_guard g(lock);
    if (storeRoot.empty()) return;
    if (now >= nextScan) {
        nextScan = now + rescanEvery;
        rescan();
    }
    if (!on) return;
    bool keepNow = keepAsked.exchange(false);
    for (size_t i = 0; i < profiles.size(); i++) {
        if (keepNow) keep(profiles[i], int(i + 1));
        else check(profiles[i], int(i + 1), inGame);
    }
    if (keepNow) {
        resetSeen = false;
        state.restartNeeded = false;
        state.gaveUp = false;
        say(info, "settings guard: current settings kept as the new copy");
    }
    refreshStatus();
}

bool enabled() { return on; }

void setEnabled(bool value) {
    on = value;
    std::lock_guard g(lock);
    if (offFile.empty()) return;
    std::error_code ec;
    if (value) fs::remove(offFile, ec);
    else writeAll(offFile, "off\n");
}

void healthy() {
    std::lock_guard g(lock);
    if (resetSeen) return;
    for (auto& p : profiles)
        if (p.restores) {
            p.restores = 0;
            saveState(p);
        }
}

void keepCurrent() {
    keepAsked = true;
    nextTick = 0;
}

void finish() {
    std::unique_lock g(lock, std::try_to_lock);
    if (!g.owns_lock() || !resetSeen || !on) return;
    for (auto& p : profiles)
        if (p.hasBackup && reset(parse(readAll(p.dir / optionsName)), p.backup)) restore(p);
}

Status status() {
    std::lock_guard g(lock);
    return state;
}

}
