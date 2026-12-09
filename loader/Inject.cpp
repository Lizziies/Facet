#include "Inject.hpp"

#include <aclapi.h>
#include <sddl.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cwctype>
#include <format>
#include <string_view>

namespace fs = std::filesystem;

namespace inject {

namespace {

std::wstring lower(std::wstring s) {
    for (auto& c : s) c = wchar_t(std::towlower(c));
    return s;
}

// the other names are guesses from the clients' download pages; OderSo is also matched by its dll name below
struct Known {
    const char* name;
    const wchar_t* needle;
};
constexpr Known known[] = {{"OderSo", L"oderso"}, {"Flarial", L"flarial"}, {"Latite", L"latite"}, {"Onix", L"onix"}, {"Horion", L"horion"}};

struct Processes {
    DWORD game = 0;
    // clients whose launcher or injector is running
    std::vector<std::string> tools;
};

Processes processes() {
    Processes found;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return found;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof(e);
    for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e)) {
        if (_wcsicmp(e.szExeFile, L"Minecraft.Windows.exe") == 0) {
            if (!found.game) found.game = e.th32ProcessID;
            continue;
        }
        std::wstring exe = lower(e.szExeFile);
        for (auto& k : known)
            if (exe.find(k.needle) != exe.npos && std::ranges::find(found.tools, k.name) == found.tools.end()) found.tools.push_back(k.name);
    }
    CloseHandle(snap);
    return found;
}

bool hasWindow(DWORD pid) {
    struct Search {
        DWORD pid;
        bool found;
    } s{pid, false};
    EnumWindows(
        [](HWND w, LPARAM lp) -> BOOL {
            auto* s = reinterpret_cast<Search*>(lp);
            DWORD owner = 0;
            GetWindowThreadProcessId(w, &owner);
            if (owner != s->pid || !IsWindowVisible(w) || GetWindowTextLengthW(w) == 0) return TRUE;
            s->found = true;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&s));
    return s.found;
}

struct Modules {
    std::vector<std::wstring> names;
    // FNV-1a over the names in load order, changes whenever a dll comes or goes
    size_t hash = 0;
    // a system dll loaded from outside the Windows folder: how OderSo and similar loaders get into the game
    bool proxy = false;
};

bool proxyName(std::wstring_view m) { return m == L"dxgi.dll" || m == L"d3d11.dll" || m == L"dinput8.dll" || m == L"winmm.dll" || m == L"version.dll"; }

std::wstring windowsDir() {
    wchar_t dir[MAX_PATH]{};
    GetWindowsDirectoryW(dir, MAX_PATH);
    return lower(dir);
}

std::optional<Modules> modules(DWORD pid, bool& denied) {
    static const std::wstring windows = windowsDir();
    denied = false;
    Modules mods;
    mods.hash = 14695981039346656037ull;
    HANDLE snap = INVALID_HANDLE_VALUE;
    // the snapshot fails with ERROR_BAD_LENGTH while the target is loading modules
    for (int i = 0; i < 10 && snap == INVALID_HANDLE_VALUE; i++) {
        snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snap != INVALID_HANDLE_VALUE) break;
        DWORD err = GetLastError();
        if (err == ERROR_ACCESS_DENIED) {
            denied = true;
            return std::nullopt;
        }
        if (err != ERROR_BAD_LENGTH) return std::nullopt;
        Sleep(5);
    }
    if (snap == INVALID_HANDLE_VALUE) return std::nullopt;
    MODULEENTRY32W m{};
    m.dwSize = sizeof(m);
    for (BOOL ok = Module32FirstW(snap, &m); ok; ok = Module32NextW(snap, &m)) {
        auto& name = mods.names.emplace_back(lower(m.szModule));
        for (wchar_t c : name) mods.hash = (mods.hash ^ size_t(c)) * 1099511628211ull;
        mods.hash = (mods.hash ^ size_t('/')) * 1099511628211ull;
        if (proxyName(name) && !windows.empty() && !lower(m.szExePath).starts_with(windows)) mods.proxy = true;
    }
    CloseHandle(snap);
    return mods;
}

// OderSo ships its client as "<game version>.dll" (e.g. 1.26.65.dll)
std::vector<std::string> clients(const std::vector<std::wstring>& mods) {
    std::vector<std::string> found;
    for (auto& k : known)
        for (auto& m : mods)
            if (m.find(k.needle) != m.npos || (std::string_view(k.name) == "OderSo" && m.starts_with(L"1.2") && m.ends_with(L".dll"))) {
                found.push_back(k.name);
                break;
            }
    return found;
}

bool hasFacet(const std::vector<std::wstring>& mods) {
    for (auto& m : mods)
        if (m == L"facet.dll") return true;
    return false;
}

// Facet's DllMain creates this mutex, so a copy under another file name counts too. An AppContainer
// build would keep it in its own namespace, which is why the module name stays as the fallback.
bool facetMutex(DWORD pid) {
    auto name = std::format(L"Local\\FacetLoaded-{}", pid);
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, name.c_str());
    if (!m) return GetLastError() == ERROR_ACCESS_DENIED;
    CloseHandle(m);
    return true;
}

std::string fileVersion(DWORD pid) {
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return {};
    wchar_t path[MAX_PATH * 4]{};
    DWORD size = DWORD(std::size(path));
    BOOL named = QueryFullProcessImageNameW(p, 0, path, &size);
    CloseHandle(p);
    if (!named) return {};
    DWORD bytes = GetFileVersionInfoSizeW(path, nullptr);
    if (!bytes) return {};
    std::vector<char> data(bytes);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT len = 0;
    if (!GetFileVersionInfoW(path, 0, bytes, data.data()) || !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &len) || !info ||
        len < sizeof(VS_FIXEDFILEINFO))
        return {};
    return std::format("{}.{}.{}", HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS), HIWORD(info->dwFileVersionLS));
}

}

std::optional<Game> scan() {
    auto running = processes();
    DWORD pid = running.game;
    if (!pid) return std::nullopt;
    static DWORD versionPid = 0;
    static std::string version;
    if (versionPid != pid || version.empty()) {
        version = fileVersion(pid);
        versionPid = pid;
    }
    Game g;
    g.pid = pid;
    g.window = hasWindow(pid);
    g.version = version;
    g.facet = facetMutex(pid);
    bool denied = false;
    auto mods = modules(pid, denied);
    if (!mods) {
        g.unknown = true;
        g.accessDenied = denied;
        return g;
    }
    g.clients = clients(mods->names);
    g.facet = g.facet || hasFacet(mods->names);
    g.modules = mods->hash;
    for (auto& t : running.tools)
        if (std::ranges::find(g.clients, t) == g.clients.end()) {
            g.pending = t;
            break;
        }
    if (g.pending.empty() && mods->proxy && g.clients.empty()) g.pending = "client";
    return g;
}

bool alive(DWORD pid) {
    HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!p) return false;
    bool running = WaitForSingleObject(p, 0) == WAIT_TIMEOUT;
    CloseHandle(p);
    return running;
}

// Packaged builds of the game read the dll through an AppContainer token; GDK builds don't need it, but it is harmless.
DWORD grant(const fs::path& dll) {
    PACL old = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    DWORD err = GetNamedSecurityInfoW(dll.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &old, nullptr, &sd);
    if (err != ERROR_SUCCESS) return err;
    PSID sids[2]{};
    EXPLICIT_ACCESSW ea[2]{};
    const wchar_t* names[2] = {L"S-1-15-2-1", L"S-1-15-2-2"};
    int count = 0;
    for (auto* name : names) {
        if (!ConvertStringSidToSidW(name, &sids[count])) continue;
        auto& e = ea[count];
        e.grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE;
        e.grfAccessMode = GRANT_ACCESS;
        e.grfInheritance = NO_INHERITANCE;
        e.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        e.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
        e.Trustee.ptstrName = static_cast<LPWSTR>(sids[count]);
        count++;
    }
    PACL acl = nullptr;
    err = count ? SetEntriesInAclW(ULONG(count), ea, old, &acl) : GetLastError();
    if (err == ERROR_SUCCESS) {
        std::wstring path = dll.wstring();
        err = SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, acl, nullptr);
    }
    if (acl) LocalFree(acl);
    for (auto* sid : sids)
        if (sid) LocalFree(sid);
    LocalFree(sd);
    return err;
}

Result load(DWORD pid, const fs::path& dll) {
    std::error_code ec;
    if (!fs::is_regular_file(dll, ec)) return Result::missing;
    HANDLE p = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
    if (!p) return Result::noAccess;
    std::wstring path = dll.wstring();
    size_t bytes = (path.size() + 1) * sizeof(wchar_t);
    void* mem = VirtualAllocEx(p, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mem) {
        CloseHandle(p);
        return Result::noMemory;
    }
    // kernel32 sits at the same address in every process of a session, so the loader's LoadLibraryW works there too
    auto entry = reinterpret_cast<LPTHREAD_START_ROUTINE>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW")));
    Result r = Result::rejected;
    if (!WriteProcessMemory(p, mem, path.c_str(), bytes, nullptr)) {
        r = Result::writeFailed;
    } else if (HANDLE t = CreateRemoteThread(p, nullptr, 0, entry, mem, 0, nullptr); !t) {
        r = Result::threadFailed;
    } else {
        DWORD wait = WaitForSingleObject(t, 10000);
        DWORD code = 0;
        if (wait == WAIT_OBJECT_0) GetExitCodeThread(t, &code);
        CloseHandle(t);
        if (wait != WAIT_OBJECT_0) {
            // LoadLibraryW may still be reading the path, so the buffer stays
            CloseHandle(p);
            return Result::timeout;
        }
        // the exit code is only the low half of the module handle, so zero can still be a success;
        // zero with the mutex present means a copy of Facet was already in and DllMain refused this one
        bool ignoredDenied = false;
        auto mods = code ? std::nullopt : modules(pid, ignoredDenied);
        if (code != 0 || facetMutex(pid) || (mods && hasFacet(mods->names))) r = Result::ok;
    }
    VirtualFreeEx(p, mem, 0, MEM_RELEASE);
    CloseHandle(p);
    return r;
}

const char* describe(Result r) {
    switch (r) {
    case Result::ok: return "Facet is loaded.";
    case Result::missing: return "Facet.dll is no longer next to the loader.";
    case Result::noAccess: return "Minecraft can't be opened. Start the loader as administrator.";
    case Result::noMemory: return "Minecraft gave no memory to Facet.";
    case Result::writeFailed: return "Writing into Minecraft failed.";
    case Result::threadFailed: return "Minecraft blocked the loading thread. Antivirus?";
    case Result::timeout: return "Minecraft didn't answer for 10 seconds.";
    case Result::rejected: return "Minecraft refused Facet.dll. Check the log.";
    }
    return "";
}

}
