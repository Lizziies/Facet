#include "Versions.hpp"
#include "Download.hpp"
#include "Log.hpp"
#include "Store.hpp"
#include "core/Files.hpp"

#include <windows.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <ctime>
#include <format>
#include <fstream>
#include <mutex>
#include <thread>

extern const char* facetBundledSigs;
extern const char* facetBundledPackages;

namespace fs = std::filesystem;

namespace versions {

namespace {

struct Package {
    std::string build, package;
    std::vector<std::string> urls;
};

enum class Ask { none, refresh, fetch, play, remove };

std::mutex lock;
std::condition_variable wake;
std::thread thread;
Status current;
fs::path base;
std::atomic<bool> quit{false};
Ask ask = Ask::none;
std::string askFor;
std::atomic<bool> stopDownload{false};
std::string last;

constexpr uint64_t backupLimit = 4ull << 30;
constexpr int backupsKept = 3;

std::vector<int> parts(std::string_view v) {
    std::vector<int> out;
    int n = 0;
    bool digit = false;
    for (char c : v) {
        if (c >= '0' && c <= '9') {
            n = n * 10 + (c - '0');
            digit = true;
        } else if (c == '.' && digit) {
            out.push_back(n);
            n = 0;
            digit = false;
        } else {
            return {};
        }
    }
    if (digit) out.push_back(n);
    return out;
}

// major.minor.build, the part Facet's signatures and the running game's version go by
std::string game(std::string_view build) {
    auto p = parts(build);
    return p.size() >= 3 ? std::format("{}.{}.{}", p[0], p[1], p[2]) : std::string();
}

std::string shown(std::string_view build) {
    auto p = parts(build);
    return p.size() >= 3 ? std::format("{}.{}", p[1], p[2]) : std::string(build);
}

bool older(std::string_view a, std::string_view b) {
    auto pa = parts(a), pb = parts(b);
    pa.resize(3);
    pb.resize(3);
    return pa < pb;
}

std::vector<Package> packages() {
    std::vector<Package> out;
    auto j = nlohmann::json::parse(facetBundledPackages, nullptr, false);
    if (!j.is_object() || !j.contains("release") || !j["release"].is_array()) return out;
    for (auto& e : j["release"]) {
        if (!e.is_object()) continue;
        Package p{e.value("build", ""), e.value("package", ""), {}};
        if (e.contains("urls") && e["urls"].is_array())
            for (auto& u : e["urls"])
                if (u.is_string()) p.urls.push_back(u.get<std::string>());
        if (parts(p.build).size() == 4 && !p.urls.empty()) out.push_back(std::move(p));
    }
    return out;
}

bool supported(std::string_view build) {
    static const auto list = [] {
        std::vector<std::string> keys;
        auto j = nlohmann::json::parse(facetBundledSigs, nullptr, false);
        if (j.is_object() && j.contains("versions") && j["versions"].is_object())
            for (auto& [k, v] : j["versions"].items()) keys.push_back(k);
        return keys;
    }();
    return std::ranges::find(list, game(build)) != list.end();
}

// 1.26.7101.0 is the package of 1.26.71.1
std::string buildOf(const std::string& package) {
    for (auto& p : packages())
        if (p.package == package) return p.build;
    auto p = parts(package);
    if (p.size() != 4) return {};
    return std::format("{}.{}.{}.{}", p[0], p[1], p[2] / 100, p[2] % 100);
}

// only Microsoft's own download servers; the package is signed by Microsoft and Windows checks that on install
bool trusted(const std::string& url) {
    size_t scheme = url.find("://");
    if (scheme == std::string::npos) return false;
    std::string proto = url.substr(0, scheme);
    if (proto != "http" && proto != "https") return false;
    size_t end = url.find('/', scheme + 3);
    std::string host = url.substr(scheme + 3, end == std::string::npos ? std::string::npos : end - scheme - 3);
    return host.ends_with(".xboxlive.com") && host.find_first_of(":@") == std::string::npos;
}

fs::path copies() { return base / L"versions"; }
fs::path copyOf(const std::string& build) { return copies() / fs::path(build); }

bool ready(const std::string& build) {
    std::error_code ec;
    return fs::exists(copyOf(build) / L"Minecraft.Windows.exe", ec) && fs::exists(copyOf(build) / L"MicrosoftGame.config", ec);
}

uint64_t sizeOf(const fs::path& dir) {
    uint64_t n = 0;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::end(it);
         it.increment(ec))
        if (it->is_regular_file(ec)) n += it->file_size(ec);
    return n;
}

bool gameRunning() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof(e);
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &e); ok && !found; ok = Process32NextW(snap, &e))
        found = _wcsicmp(e.szExeFile, L"Minecraft.Windows.exe") == 0;
    CloseHandle(snap);
    return found;
}

std::string fileVersion(const fs::path& exe) {
    DWORD size = GetFileVersionInfoSizeW(exe.c_str(), nullptr);
    if (!size) return {};
    std::vector<char> data(size);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT len = 0;
    if (!GetFileVersionInfoW(exe.c_str(), 0, size, data.data()) || !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &len) ||
        !info || len < sizeof(VS_FIXEDFILEINFO))
        return {};
    return std::format("{}.{}.{}", HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS), HIWORD(info->dwFileVersionLS));
}

// a plain program file of this build, not the protected bytes a copy from outside the package can get
bool validExe(const fs::path& exe, const std::string& build) {
    std::ifstream in(exe, std::ios::binary);
    char head[0x400]{};
    if (!in.read(head, sizeof(head)) || head[0] != 'M' || head[1] != 'Z') return false;
    uint32_t pe = 0;
    std::memcpy(&pe, head + 0x3C, 4);
    if (pe + 4 > sizeof(head) || std::memcmp(head + pe, "PE\0\0", 4) != 0) return false;
    return fileVersion(exe) == game(build);
}

void set(Step step, const std::string& build, uint64_t done = 0, uint64_t total = 0) {
    std::scoped_lock g(lock);
    current.step = step;
    current.busy = build;
    current.done = done;
    current.total = total;
}

void fail(const std::string& build, const std::string& error, std::string_view detail) {
    loaderlog::warn(std::format("versions: {}: {}{}{}", build, error, detail.empty() ? "" : ", ", detail));
    std::scoped_lock g(lock);
    current.error = error;
    current.failed = build;
}

void saveLast() {
    std::error_code ec;
    fs::create_directories(copies(), ec);
    std::ofstream(copies() / L"versions.ini") << "last=" << last << "\n";
}

void loadLast() {
    std::ifstream in(copies() / L"versions.ini");
    std::string line;
    while (std::getline(in, line))
        if (line.starts_with("last=")) last = game(line.substr(5));
}

void list() {
    std::vector<Build> out;
    auto inst = store::installed();
    std::string storeBuild = inst ? buildOf(inst->package) : "";
    auto add = [&](const std::string& build, bool known) {
        if (std::ranges::any_of(out, [&](const Build& b) { return b.build == build; })) return;
        bool has = ready(build);
        out.push_back({build, shown(build), has, build == storeBuild, known && supported(build), has ? sizeOf(copyOf(build)) : 0});
    };
    for (auto& p : packages())
        if (supported(p.build)) add(p.build, true);
    std::error_code ec;
    for (auto& e : fs::directory_iterator(copies(), ec))
        if (e.is_directory(ec) && parts(e.path().filename().string()).size() == 4 && ready(e.path().filename().string()))
            add(e.path().filename().string(), supported(e.path().filename().string()));
    std::ranges::sort(out, [](const Build& a, const Build& b) { return parts(b.build) < parts(a.build); });
    std::scoped_lock g(lock);
    current.builds = std::move(out);
}

// copies every file with progress; a file that cannot be read from outside the package is copied from inside it
bool copyTree(const fs::path& from, const fs::path& to, const std::string& build, Step step, std::string& error) {
    std::error_code ec;
    std::vector<fs::directory_entry> files;
    uint64_t total = 0;
    for (auto it = fs::recursive_directory_iterator(from, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::end(it);
         it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        files.push_back(*it);
        total += it->file_size(ec);
    }
    if (ec || files.empty()) {
        error = "Could not read the installed game";
        return false;
    }
    ULARGE_INTEGER free{};
    fs::create_directories(to, ec);
    if (GetDiskFreeSpaceExW(to.c_str(), &free, nullptr, nullptr) && free.QuadPart < total + (512ull << 20)) {
        error = "Not enough free disk space";
        return false;
    }
    uint64_t done = 0;
    for (auto& f : files) {
        if (quit) return false;
        fs::path rel = fs::relative(f.path(), from, ec);
        fs::path dest = to / rel;
        fs::create_directories(dest.parent_path(), ec);
        files::copy(f.path(), dest, true, ec);
        // the bootstrapper and other helper programs are not needed to start the game itself
        if (ec && f.path().extension() == L".exe" && rel != L"Minecraft.Windows.exe") ec.clear();
        if (ec && rel != L"Minecraft.Windows.exe") {
            error = "Could not copy the game";
            loaderlog::warn(std::format("versions: copy failed at a game file ({})", ec.value()));
            return false;
        }
        done += f.file_size(ec);
        set(step, build, done, total);
    }
    return true;
}

bool copyOut(const fs::path& from, const std::string& build, Step step) {
    fs::path part = copies() / fs::path(build + ".part");
    std::error_code ec;
    fs::remove_all(part, ec);
    std::string error;
    set(step, build);
    if (!copyTree(from, part, build, step, error)) {
        fs::remove_all(part, ec);
        if (!quit) fail(build, error, "");
        return false;
    }
    fs::path exe = part / L"Minecraft.Windows.exe";
    if (!validExe(exe, build)) {
        loaderlog::info("versions: the game's program file is protected, copying it from inside the package");
        if (!store::copyInside(from / L"Minecraft.Windows.exe", exe, quit) || !validExe(exe, build)) {
            fs::remove_all(part, ec);
            fail(build, "Could not copy the game's program file", "");
            return false;
        }
    }
    fs::remove_all(copyOf(build), ec);
    fs::rename(part, copyOf(build), ec);
    if (ec) {
        fail(build, "Could not copy the game", std::format("rename failed ({})", ec.value()));
        return false;
    }
    loaderlog::info(std::format("versions: {} ready in Facet's folder ({} MB)", build, sizeOf(copyOf(build)) >> 20));
    return true;
}

bool download(const Package& p, fs::path& file) {
    file = copies() / L"download" / fs::path(p.package + ".msixvc");
    stopDownload = false;
    for (auto& url : p.urls) {
        if (!trusted(url)) continue;
        std::string error, detail;
        set(Step::downloading, p.build);
        bool ok = download::file(url, file, [&](uint64_t done, uint64_t total) {
            set(Step::downloading, p.build, done, total);
            return !stopDownload.load() && !quit;
        }, error, detail);
        if (ok) return true;
        if (stopDownload || quit) {
            loaderlog::info(std::format("versions: download of {} stopped", p.build));
            return false;
        }
        loaderlog::warn(std::format("versions: download of {} failed: {}", p.build, detail));
        if (error == "Not enough free disk space") {
            fail(p.build, error, "");
            return false;
        }
        if (&url == &p.urls.back()) fail(p.build, error, "");
    }
    return false;
}

void fetchNow(const std::string& build) {
    if (ready(build)) return;
    auto inst = store::installed();
    std::string storeBuild = inst ? buildOf(inst->package) : "";
    if (inst && storeBuild == build) {
        copyOut(inst->folder, build, Step::copying);
        return;
    }
    auto all = packages();
    auto p = std::ranges::find_if(all, [&](const Package& x) { return x.build == build; });
    if (p == all.end()) {
        fail(build, "No download known for this version", "");
        return;
    }
    if (gameRunning()) {
        fail(build, "Close Minecraft first", "");
        return;
    }
    // Windows replaces the installed version, so a supported one is kept in Facet's folder before that
    if (inst && supported(storeBuild) && !ready(storeBuild) && !copyOut(inst->folder, storeBuild, Step::keeping)) return;
    fs::path file;
    if (!download(*p, file)) return;
    set(Step::installing, build);
    loaderlog::info(std::format("versions: installing {} through Windows", build));
    std::string error, detail;
    if (!store::install(file, quit, error, detail)) {
        // a broken package at its full size would otherwise count as downloaded on every later try (the server
        // answers 416), so the next Get starts the download afresh
        if (!quit) {
            std::error_code ec;
            fs::remove(file, ec);
            loaderlog::info(std::format("versions: the package of {} was removed, the next try downloads it again", build));
        }
        fail(build, error, detail);
        return;
    }
    inst = store::installed();
    if (!inst || buildOf(inst->package) != build) {
        fail(build, "Windows could not install this version", inst ? "installed " + inst->package : "no package after install");
        return;
    }
    {
        std::scoped_lock g(lock);
        current.note = "Windows' own Minecraft is this version now, until the Store updates it";
    }
    if (copyOut(inst->folder, build, Step::copying)) {
        std::error_code ec;
        fs::remove(file, ec);
    }
}

fs::path worldsRoot() {
    PWSTR roaming = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) return {};
    fs::path p = fs::path(roaming) / L"Minecraft Bedrock" / L"Users";
    CoTaskMemFree(roaming);
    return p;
}

std::string stamp() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_s(&tm, &t);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H-%M-%S", &tm);
    return buf;
}

void prune() {
    std::error_code ec;
    std::vector<fs::path> dirs;
    for (auto& e : fs::directory_iterator(base / L"backups", ec))
        if (e.is_directory(ec)) dirs.push_back(e.path());
    std::ranges::sort(dirs);
    for (size_t i = 0; i + backupsKept < dirs.size(); i++) fs::remove_all(dirs[i], ec);
}

// A world opened in an older version loses what that version doesn't know, so the worlds are copied first. False
// when the copy did not finish; the older version is not started then.
bool backup(const std::string& from, const std::string& to) {
    std::error_code ec;
    std::vector<std::pair<fs::path, fs::path>> worlds;
    uint64_t total = 0;
    for (auto& profile : fs::directory_iterator(worldsRoot(), ec)) {
        fs::path w = profile.path() / L"games" / L"com.mojang" / L"minecraftWorlds";
        if (!fs::is_directory(w, ec) || fs::is_empty(w, ec)) continue;
        worlds.emplace_back(w, profile.path().filename());
        total += sizeOf(w);
    }
    if (worlds.empty()) return true;
    if (total > backupLimit) {
        loaderlog::warn(std::format("versions: worlds are {} MB, more than a backup takes", total >> 20));
        std::scoped_lock g(lock);
        current.note = "Worlds over 4 GB are not backed up, copy them yourself before opening one";
        return true;
    }
    fs::create_directories(base / L"backups", ec);
    const auto room = fs::space(base / L"backups", ec);
    if (!ec && room.available < total + (256ull << 20)) {
        loaderlog::warn(std::format("versions: {} MB free, too little for a backup of {} MB", room.available >> 20, total >> 20));
        return false;
    }
    fs::path dest = base / L"backups" / fs::path(std::format("{} {} to {}", stamp(), from, to));
    uint64_t done = 0;
    int failed = 0;
    set(Step::backing, to, 0, total);
    for (auto& [src, profile] : worlds) {
        if (quit) {
            fs::remove_all(dest, ec);
            return false;
        }
        for (auto it = fs::recursive_directory_iterator(src, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::end(it);
             it.increment(ec)) {
            fs::path out = dest / profile / L"minecraftWorlds" / fs::relative(it->path(), src, ec);
            if (it->is_directory(ec)) {
                fs::create_directories(out, ec);
                continue;
            }
            fs::create_directories(out.parent_path(), ec);
            std::error_code copyEc;
            files::copy(it->path(), out, true, copyEc);
            if (copyEc) failed++;
            done += it->file_size(ec);
            set(Step::backing, to, done, total);
        }
        if (ec) failed++;
    }
    if (failed) {
        loaderlog::warn(std::format("versions: {} files of the worlds could not be backed up", failed));
        fs::remove_all(dest, ec);
        return false;
    }
    prune();
    loaderlog::info(std::format("versions: worlds backed up before starting an older version ({} MB)", total >> 20));
    std::scoped_lock g(lock);
    current.note = "Your worlds were backed up before the older version starts";
    return true;
}

void playNow(const std::string& build) {
    if (!ready(build)) {
        fail(build, "This version is not in Facet's folder yet", "");
        return;
    }
    if (gameRunning()) {
        fail(build, "Minecraft is already running", "");
        return;
    }
    std::string before;
    {
        std::scoped_lock g(lock);
        before = last;
    }
    if (!before.empty() && older(build, before) && !backup(before, game(build))) {
        if (!quit) fail(build, "Your worlds could not be backed up, so the older version did not start. Free some disk space and try again", "");
        return;
    }
    set(Step::starting, build);
    fs::path dir = copyOf(build);
    std::wstring exe = (dir / L"Minecraft.Windows.exe").wstring();
    std::wstring cmd = L"\"" + exe + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
        fail(build, "Minecraft could not be started", std::format("CreateProcess failed ({})", GetLastError()));
        return;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    loaderlog::info(std::format("versions: started {}", build));
    std::scoped_lock g(lock);
    last = game(build);
    saveLast();
    current.starts++;
}

void removeNow(const std::string& build) {
    if (gameRunning()) {
        fail(build, "Close Minecraft first", "");
        return;
    }
    std::error_code ec;
    fs::remove_all(copyOf(build), ec);
    if (ec) fail(build, "Could not remove this version", std::format("remove failed ({})", ec.value()));
    else loaderlog::info(std::format("versions: removed {}", build));
}

void run() {
    std::unique_lock guard(lock);
    while (!quit) {
        wake.wait(guard, [] { return quit || ask != Ask::none; });
        if (quit) break;
        Ask what = std::exchange(ask, Ask::none);
        std::string build = askFor;
        if (what != Ask::refresh) {
            current.error.clear();
            current.failed.clear();
            current.note.clear();
        }
        guard.unlock();
        if (what == Ask::fetch) fetchNow(build);
        else if (what == Ask::play) playNow(build);
        else if (what == Ask::remove) removeNow(build);
        if (quit) break;
        list();
        set(Step::idle, "");
        guard.lock();
    }
}

void post(Ask what, const std::string& build) {
    std::scoped_lock g(lock);
    if (current.step != Step::idle || (ask != Ask::none && ask != Ask::refresh)) return;
    ask = what;
    askFor = build;
    if (what != Ask::refresh) {
        current.step = Step::working;
        current.busy = build;
    }
    wake.notify_all();
}

}

void start(const fs::path& root) {
    base = root;
    loadLast();
    quit = false;
    ask = Ask::refresh;
    thread = std::thread(run);
}

void stop() {
    {
        std::scoped_lock g(lock);
        quit = true;
        stopDownload = true;
    }
    wake.notify_all();
    if (thread.joinable()) thread.join();
}

Status status() {
    std::scoped_lock g(lock);
    return current;
}

void refresh() { post(Ask::refresh, ""); }
void fetch(const std::string& build) { post(Ask::fetch, build); }
void play(const std::string& build) { post(Ask::play, build); }
void remove(const std::string& build) { post(Ask::remove, build); }
void cancel() { stopDownload = true; }

void seen(const std::string& version) {
    std::string v = game(version);
    std::scoped_lock g(lock);
    if (v.empty() || v == last) return;
    last = v;
    saveLast();
}

fs::path folder() { return copies(); }

}
