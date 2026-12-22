#include "Usage.hpp"

#include "Log.hpp"
#include "UsageFile.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <array>
#include <condition_variable>
#include <format>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#ifndef FACET_VERSION
#define FACET_VERSION "dev"
#endif

namespace fs = std::filesystem;

namespace usage {

namespace {

constexpr wchar_t host[] = L"facet-client.pages.dev";
constexpr wchar_t path[] = L"/api/count";
constexpr DWORD timeoutMs = 8000;
// after a count the next look at usage.ini waits an hour, after a failed one half an hour
constexpr ULONGLONG afterCount = 60ull * 60 * 1000, afterFailure = 30ull * 60 * 1000;

std::mutex lock;
std::condition_variable wake;
std::thread thread;
fs::path dir;
bool on = false;
bool quit = false;
bool due = false;
bool forget = false;
ULONGLONG quietUntil = 0;
// the request in flight; stop() and turning the count off close it, which ends a blocked send at once
HINTERNET active = nullptr;
bool warned = false;

std::string today() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    return std::format("{:04}-{:02}-{:02}", t.wYear, t.wMonth, t.wDay);
}

std::optional<std::string> newId() {
    std::array<unsigned char, 16> bytes{};
    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, bytes.data(), ULONG(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG)))
        return std::nullopt;
    return usagefile::hex(bytes.data(), bytes.size());
}

fs::path file() { return dir / L"usage.ini"; }

usagefile::State load() {
    std::ifstream in(file(), std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return usagefile::read(text);
}

bool save(const usagefile::State& s) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    fs::path temp = file();
    temp += L".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << usagefile::write(s);
        if (!out) return false;
    }
    return MoveFileExW(temp.c_str(), file().c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

void warnOnce(const std::string& msg) {
    if (warned) return;
    warned = true;
    loaderlog::warn(msg);
}

bool track(HINTERNET request) {
    std::lock_guard g(lock);
    if (quit || !on) return false;
    active = request;
    return true;
}

// closes the request unless stop() or the switch already did
void untrack(HINTERNET request) {
    {
        std::lock_guard g(lock);
        if (active != request) return;
        active = nullptr;
    }
    WinHttpCloseHandle(request);
}

// the HTTP status, 0 when the counter was not reached
DWORD send(const std::string& body) {
    std::wstring agent = L"FacetLoader/";
    for (char c : std::string_view(FACET_VERSION)) agent += wchar_t(c);
    HINTERNET session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return 0;
    WinHttpSetTimeouts(session, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }
    DWORD status = 0;
    HINTERNET connection = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"POST", path, nullptr, WINHTTP_NO_REFERER,
                                                        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                   : nullptr;
    if (request && track(request)) {
        DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER, noCookies = WINHTTP_DISABLE_COOKIES;
        WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof(never));
        WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &noCookies, sizeof(noCookies));
        auto data = const_cast<char*>(body.data());
        DWORD size = DWORD(body.size()), sz = sizeof(status);
        if (WinHttpSendRequest(request, L"Content-Type: application/json\r\n", DWORD(-1), data, size, size, 0) &&
            WinHttpReceiveResponse(request, nullptr))
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                &status, &sz, WINHTTP_NO_HEADER_INDEX);
        untrack(request);
    } else if (request) {
        WinHttpCloseHandle(request);
    }
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return status;
}

// true once today is counted, also when it already was
bool attempt() {
    std::string day = today();
    usagefile::State s = load();
    if (s.day == day && usagefile::validId(s.id)) return true;
    if (!usagefile::validId(s.id)) {
        auto id = newId();
        if (!id) return false;
        s = {*id, {}};
        // an id that can't be kept would count as a new player every day
        if (!save(s)) {
            warnOnce("usage: usage.ini could not be written, nothing sent");
            return false;
        }
    }
    DWORD status = send(usagefile::body(s.id, FACET_VERSION));
    if (status < 200 || status >= 300) {
        warnOnce(status ? std::format("usage: the counter answered {}", status) : "usage: the counter could not be reached");
        return false;
    }
    s.day = day;
    save(s);
    loaderlog::info("usage: counted for today");
    return true;
}

void run() {
    std::unique_lock g(lock);
    while (true) {
        wake.wait(g, [] { return quit || forget || (due && on); });
        if (quit) return;
        if (forget) {
            forget = false;
            g.unlock();
            std::error_code ec;
            bool removed = fs::remove(file(), ec);
            if (removed) loaderlog::info("usage: count turned off, the random id is deleted");
            g.lock();
            continue;
        }
        due = false;
        quietUntil = GetTickCount64() + afterFailure;
        g.unlock();
        bool counted = attempt();
        g.lock();
        if (counted) quietUntil = GetTickCount64() + afterCount;
    }
}

void abortActive() {
    HINTERNET request = nullptr;
    {
        std::lock_guard g(lock);
        request = active;
        active = nullptr;
    }
    if (request) WinHttpCloseHandle(request);
}

}

void start(const fs::path& root, bool enabled) {
    if (root.empty() || !usagefile::counts(FACET_VERSION)) return;
    dir = root;
    on = enabled;
    quit = false;
    due = false;
    quietUntil = 0;
    // off from the start: an id left from before goes, like when the switch is turned off
    forget = !enabled;
    thread = std::thread(run);
}

void stop() {
    {
        std::lock_guard g(lock);
        quit = true;
    }
    abortActive();
    wake.notify_all();
    if (thread.joinable()) thread.join();
}

void setOn(bool enabled) {
    {
        std::lock_guard g(lock);
        if (on == enabled || !thread.joinable()) return;
        on = enabled;
        if (!enabled) {
            forget = true;
            due = false;
        } else {
            quietUntil = 0;
        }
    }
    if (!enabled) abortActive();
    wake.notify_all();
}

void inGame() {
    std::lock_guard g(lock);
    if (!on || due || GetTickCount64() < quietUntil) return;
    due = true;
    wake.notify_all();
}

}
