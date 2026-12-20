#include "Store.hpp"
#include "Log.hpp"
#include "core/Files.hpp"

#include <windows.h>
#include <appmodel.h>
#include <shlobj.h>

#include <chrono>
#include <format>
#include <fstream>
#include <regex>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace store {

namespace {

constexpr wchar_t family[] = L"Microsoft.MinecraftUWP_8wekyb3d8bbwe";

std::string narrow(std::wstring_view w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// PowerShell takes the typographic single quotes as quotes too
std::wstring literal(std::wstring_view s) {
    std::wstring q = L"'";
    for (wchar_t c : s) {
        q += c;
        if (c == L'\'' || (c >= 0x2018 && c <= 0x201B)) q += c;
    }
    return q + L"'";
}

// -EncodedCommand takes the script as base64 of UTF-16LE, so no path in it can break the command line
std::wstring encoded(std::wstring_view script) {
    static constexpr char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<unsigned char> bytes;
    for (wchar_t c : script) {
        bytes.push_back(static_cast<unsigned char>(c & 0xFF));
        bytes.push_back(static_cast<unsigned char>(c >> 8));
    }
    std::wstring out;
    for (size_t i = 0; i < bytes.size(); i += 3) {
        unsigned v = unsigned(bytes[i]) << 16;
        if (i + 1 < bytes.size()) v |= unsigned(bytes[i + 1]) << 8;
        if (i + 2 < bytes.size()) v |= bytes[i + 2];
        out += wchar_t(digits[(v >> 18) & 63]);
        out += wchar_t(digits[(v >> 12) & 63]);
        out += i + 1 < bytes.size() ? wchar_t(digits[(v >> 6) & 63]) : L'=';
        out += i + 2 < bytes.size() ? wchar_t(digits[v & 63]) : L'=';
    }
    return out;
}

fs::path powershellExe() {
    wchar_t dir[MAX_PATH]{};
    GetSystemDirectoryW(dir, MAX_PATH);
    return fs::path(dir) / L"WindowsPowerShell" / L"v1.0" / L"powershell.exe";
}

std::wstring powershellArgs(std::wstring_view script) {
    return L"-NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -EncodedCommand " + encoded(script);
}

// runs a hidden PowerShell and returns what it printed, or nothing when it could not start, ran out of time or the
// loader is leaving; a script left behind that way runs to its end
std::optional<std::string> powershell(std::wstring_view script, DWORD timeoutMs, const std::atomic<bool>* leaving = nullptr) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE readEnd = nullptr, writeEnd = nullptr;
    if (!CreatePipe(&readEnd, &writeEnd, &sa, 0)) return std::nullopt;
    SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = writeEnd;
    si.hStdError = writeEnd;
    si.hStdInput = nullptr;
    std::wstring exe = powershellExe().wstring();
    std::wstring cmd = L"\"" + exe + L"\" " + powershellArgs(script);
    PROCESS_INFORMATION pi{};
    BOOL started = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(writeEnd);
    if (!started) {
        CloseHandle(readEnd);
        return std::nullopt;
    }
    std::string out;
    auto drain = [&] {
        DWORD avail = 0;
        while (PeekNamedPipe(readEnd, nullptr, 0, nullptr, &avail, nullptr) && avail) {
            char buf[4096];
            DWORD got = 0;
            if (!ReadFile(readEnd, buf, std::min<DWORD>(avail, sizeof(buf)), &got, nullptr) || !got) break;
            if (out.size() < (1u << 16)) out.append(buf, got);
        }
    };
    ULONGLONG until = GetTickCount64() + timeoutMs;
    bool done = false;
    bool left = false;
    while (!done && !left && GetTickCount64() < until) {
        done = WaitForSingleObject(pi.hProcess, 100) == WAIT_OBJECT_0;
        drain();
        left = leaving && leaving->load();
    }
    if (!done && !left) TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(readEnd);
    if (!done) return std::nullopt;
    return out;
}

// GDK games keep their files in a Content folder below the package root
fs::path gameFolder(const fs::path& root) {
    std::error_code ec;
    if (fs::exists(root / L"Minecraft.Windows.exe", ec)) return root;
    if (fs::exists(root / L"Content" / L"Minecraft.Windows.exe", ec)) return root / L"Content";
    return root;
}

bool said(const std::string& out, std::string_view line) {
    size_t at = 0;
    while (at <= out.size()) {
        size_t end = out.find('\n', at);
        std::string_view l = std::string_view(out).substr(at, end == std::string::npos ? std::string::npos : end - at);
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.remove_suffix(1);
        if (l == line) return true;
        if (end == std::string::npos) break;
        at = end + 1;
    }
    return false;
}

std::string hresult(const std::string& out) {
    std::smatch m;
    static const std::regex code("error (0x[0-9A-Fa-f]{8})");
    return std::regex_search(out, m, code) ? m[1].str() : std::string();
}

const char* explain(const std::string& code) {
    if (code == "0x80073D02") return "Close Minecraft first";
    if (code == "0x80073CF3" || code == "0x80073CFB") return "Windows refused this version next to the installed one";
    if (code == "0x80073D05" || code == "0x80073D06") return "Windows refused this version next to the installed one";
    if (code == "0x80070070" || code == "0x80073D0B") return "Not enough free disk space";
    if (code.starts_with("0x87E1") || code.starts_with("0x803F")) return "Windows found no Minecraft licence on this Microsoft account";
    return "Windows could not install this version";
}

// Add-AppxPackage names the deployment HRESULT in its message ("... HRESULT: 0x80073CF3, ..."); the exception's own
// HResult is only the fallback
std::wstring attempt(std::wstring_view body) {
    return L"$ErrorActionPreference = 'Stop'\n$ProgressPreference = 'SilentlyContinue'\ntry { " + std::wstring(body) +
           L"; 'ok' } catch { $m = [regex]::Match($_.Exception.Message, '0x[0-9A-Fa-f]{8}'); "
           L"if ($m.Success) { 'error ' + $m.Value } else { 'error 0x{0:X8}' -f $_.Exception.HResult } }";
}

std::wstring installScript(const fs::path& msixvc, const std::optional<fs::path>& volume) {
    std::wstring add = L"Add-AppxPackage -Path " + literal(msixvc.wstring()) + L" -ForceUpdateFromAnyVersion";
    if (!volume) return attempt(add);
    return attempt(L"try { " + add + L" -Volume " + literal(volume->wstring()) + L" } catch { " + add + L" }");
}

std::wstring copyScript(const fs::path& from, const fs::path& to, std::wstring_view app) {
    std::wstring copy = L"Copy-Item -LiteralPath " + literal(from.wstring()) + L" -Destination " + literal(to.wstring()) + L" -Force";
    return attempt(L"Invoke-CommandInDesktopPackage -PackageFamilyName " + literal(family) + L" -AppId " + literal(app) + L" -Command " +
                   literal(powershellExe().wstring()) + L" -Args " + literal(powershellArgs(copy)));
}

// the Xbox app installs games to X:\XboxGames; a first install goes there as well, so the files stay readable
std::optional<fs::path> xboxGames() {
    wchar_t sys[MAX_PATH]{};
    GetSystemDirectoryW(sys, MAX_PATH);
    std::vector<wchar_t> drives{sys[0]};
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; i++)
        if (mask & (1u << i)) drives.push_back(wchar_t(L'A' + i));
    std::error_code ec;
    for (wchar_t d : drives) {
        fs::path p = std::wstring{d, L':', L'\\'} + L"XboxGames";
        if (fs::is_directory(p, ec)) return p;
    }
    return std::nullopt;
}

std::wstring appId(const fs::path& folder) {
    std::ifstream in(folder / L"appxmanifest.xml");
    if (!in) in.open(folder.parent_path() / L"appxmanifest.xml");
    std::string xml((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::smatch m;
    static const std::regex id("<Application[^>]*\\sId=\"([A-Za-z0-9_.]+)\"");
    if (std::regex_search(xml, m, id)) return std::wstring(m[1].first, m[1].second);
    return L"Game";
}

uint64_t sizeOf(const fs::path& p) {
    std::error_code ec;
    auto n = fs::file_size(p, ec);
    return ec ? 0 : n;
}

bool readable(const fs::path& p) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

// a packaged process may have its writes to FOLDERID_LocalAppData moved into the package's own cache
std::optional<fs::path> redirected(const fs::path& to) {
    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) return std::nullopt;
    fs::path base(local);
    CoTaskMemFree(local);
    std::error_code ec;
    fs::path rel = fs::relative(to, base, ec);
    if (ec || rel.empty() || *rel.begin() == L"..") return std::nullopt;
    return base / L"Packages" / family / L"LocalCache" / L"Local" / rel;
}

}

std::optional<Install> installed() {
    UINT32 count = 0, length = 0;
    LONG r = GetPackagesByPackageFamily(family, &count, nullptr, &length, nullptr);
    if (r != ERROR_INSUFFICIENT_BUFFER || !count) return std::nullopt;
    std::vector<PWSTR> names(count);
    std::vector<wchar_t> buf(length);
    if (GetPackagesByPackageFamily(family, &count, names.data(), &length, buf.data()) != ERROR_SUCCESS) return std::nullopt;
    for (UINT32 i = 0; i < count; i++) {
        std::wstring full = names[i];
        // Microsoft.MinecraftUWP_1.26.7101.0_x64__8wekyb3d8bbwe
        size_t a = full.find(L'_'), b = a == std::wstring::npos ? a : full.find(L'_', a + 1);
        if (b == std::wstring::npos || full.find(L"_x64_") == std::wstring::npos) continue;
        UINT32 pathLength = 0;
        if (GetPackagePathByFullName(full.c_str(), &pathLength, nullptr) != ERROR_INSUFFICIENT_BUFFER) continue;
        std::wstring path(pathLength, L'\0');
        if (GetPackagePathByFullName(full.c_str(), &pathLength, path.data()) != ERROR_SUCCESS) continue;
        path.resize(wcslen(path.c_str()));
        return Install{narrow(std::wstring_view(full).substr(a + 1, b - a - 1)), gameFolder(path)};
    }
    return std::nullopt;
}

bool install(const fs::path& msixvc, const std::atomic<bool>& leaving, std::string& error, std::string& detail) {
    std::optional<fs::path> volume = installed() ? std::nullopt : xboxGames();
    auto out = powershell(installScript(msixvc, volume), 45 * 60 * 1000, &leaving);
    if (!out) {
        error = "Windows could not install this version";
        detail = leaving ? "the loader closed while windows installed it" : "powershell did not finish";
        return false;
    }
    if (said(*out, "ok")) return true;
    std::string code = hresult(*out);
    error = explain(code);
    detail = code.empty() ? "add-appxpackage failed without a code" : "add-appxpackage failed with " + code;
    return false;
}

bool copyInside(const fs::path& from, const fs::path& to, const std::atomic<bool>& leaving) {
    auto inst = installed();
    if (!inst) return false;
    std::error_code ec;
    fs::remove(to, ec);
    auto moved = redirected(to);
    if (moved) fs::remove(*moved, ec);
    auto out = powershell(copyScript(from, to, appId(inst->folder)), 60 * 1000);
    if (!out || !said(*out, "ok")) {
        loaderlog::warn(std::format("versions: copy inside the package did not start ({})", out ? hresult(*out) : "no answer"));
        return false;
    }
    // the copy runs on after the cmdlet returns
    uint64_t want = sizeOf(from);
    for (int i = 0; i < 180 && !leaving; i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        if (want && sizeOf(to) == want && readable(to)) return true;
        if (moved && want && sizeOf(*moved) == want && readable(*moved)) {
            fs::rename(*moved, to, ec);
            if (ec) files::copy(*moved, to, true, ec);
            fs::remove(*moved, ec);
            return sizeOf(to) == want;
        }
    }
    return false;
}

}
