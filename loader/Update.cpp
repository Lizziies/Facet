#include "Update.hpp"
#include "Inject.hpp"
#include "Log.hpp"
#include "Worker.hpp"

#include <json.hpp>

#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cwctype>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
#include <sstream>
#include <string_view>
#include <thread>
#include <vector>

#ifndef FACET_VERSION
#define FACET_VERSION "0.0.0"
#endif

#ifndef FACET_REPO_OWNER
#define FACET_REPO_OWNER "Lizziies"
#endif

#ifndef FACET_REPO_NAME
#define FACET_REPO_NAME "Facet"
#endif

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif

namespace fs = std::filesystem;
using nlohmann::json;

namespace update {

namespace {

struct Release {
    std::string tag;
    std::string version;
    std::string dllUrl;
    std::string loaderUrl;
    std::string sumsUrl;
};

struct Handle {
    HINTERNET h = nullptr;
    explicit Handle(HINTERNET v = nullptr) : h(v) {}
    ~Handle() {
        if (h) WinHttpCloseHandle(h);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : h(other.h) { other.h = nullptr; }
    Handle& operator=(Handle&& other) noexcept {
        if (this != &other) {
            if (h) WinHttpCloseHandle(h);
            h = other.h;
            other.h = nullptr;
        }
        return *this;
    }
    explicit operator bool() const { return h != nullptr; }
};

std::mutex lock;
std::condition_variable wake;
std::thread workerThread;
Status current;
std::optional<Release> found;
fs::path selfExe;
fs::path targetDll;
HWND ownerWindow = nullptr;
bool quit = false;
bool beginRequested = false;
std::atomic<bool> restartFlag{false};

std::mutex sessionLock;
HINTERNET activeSession = nullptr;
bool sessionAborted = false;

struct TrackedSession {
    HINTERNET h = nullptr;
    bool open(const std::wstring& ua) {
        HINTERNET s = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!s) return false;
        std::scoped_lock g(sessionLock);
        if (sessionAborted) {
            WinHttpCloseHandle(s);
            return false;
        }
        activeSession = s;
        h = s;
        return true;
    }
    void close() {
        if (!h) return;
        HINTERNET toClose = nullptr;
        {
            std::scoped_lock g(sessionLock);
            if (activeSession == h) {
                activeSession = nullptr;
                toClose = h;
            }
            h = nullptr;
        }
        if (toClose) WinHttpCloseHandle(toClose);
    }
    ~TrackedSession() { close(); }
    TrackedSession() = default;
    TrackedSession(const TrackedSession&) = delete;
    TrackedSession& operator=(const TrackedSession&) = delete;
    explicit operator bool() const { return h != nullptr; }
};

void abortActiveHttp() {
    HINTERNET toClose = nullptr;
    {
        std::scoped_lock g(sessionLock);
        sessionAborted = true;
        toClose = activeSession;
        activeSession = nullptr;
    }
    if (toClose) WinHttpCloseHandle(toClose);
}

std::wstring widen(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n);
    return out;
}

std::string narrow(std::wstring_view w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::string lowerAscii(std::string s) {
    for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::wstring lowerWide(std::wstring s) {
    for (auto& c : s) c = wchar_t(std::towlower(c));
    return s;
}

std::string coreVersion(std::string v) {
    if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) v.erase(0, 1);
    if (auto suffix = v.find_first_of("-+"); suffix != std::string::npos) v.erase(suffix);
    return v;
}

std::vector<int> parseParts(std::string v) {
    if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) v.erase(0, 1);
    if (auto suffix = v.find_first_of("-+"); suffix != std::string::npos) {
        auto extra = v.substr(suffix + 1);
        if (extra.empty() || extra.front() == '.' || extra.back() == '.' || extra.find("..") != std::string::npos ||
            extra.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-+") != std::string::npos)
            return {};
        v.erase(suffix);
    }
    if (v.empty() || v.back() == '.') return {};
    std::vector<int> out;
    std::stringstream ss(v);
    std::string item;
    while (std::getline(ss, item, '.')) {
        if (item.empty()) return {};
        int value = 0;
        auto parsed = std::from_chars(item.data(), item.data() + item.size(), value);
        if (parsed.ec != std::errc{} || parsed.ptr != item.data() + item.size() || value < 0) return {};
        out.push_back(value);
    }
    return out;
}

bool isNewer(const std::string& candidate, const std::string& installed) {
    auto a = parseParts(candidate);
    auto b = parseParts(installed);
    if (a.empty()) return false;
    if (b.empty()) b = {0};
    size_t n = std::max(a.size(), b.size());
    a.resize(n, 0);
    b.resize(n, 0);
    if (a != b) return std::lexicographical_compare(b.begin(), b.end(), a.begin(), a.end());
    auto prerelease = [](const std::string& tag) {
        auto end = tag.find('+');
        auto dash = tag.find('-');
        return dash < end ? tag.substr(dash + 1, end - dash - 1) : std::string();
    };
    auto first = prerelease(candidate);
    auto second = prerelease(installed);
    if (first.empty() || second.empty()) return first.empty() && !second.empty();
    std::stringstream left(first), right(second);
    std::string x, y;
    while (std::getline(left, x, '.')) {
        if (!std::getline(right, y, '.')) return true;
        if (x == y) continue;
        bool xn = x.find_first_not_of("0123456789") == std::string::npos;
        bool yn = y.find_first_not_of("0123456789") == std::string::npos;
        if (xn != yn) return !xn;
        if (xn && x.size() != y.size()) return x.size() > y.size();
        return x > y;
    }
    return false;
}

std::string latestApiUrl() {
    return std::string("https://api.github.com/repos/") + FACET_REPO_OWNER + "/" + FACET_REPO_NAME + "/releases/latest";
}

std::string expectedDownloadPrefix() {
    return lowerAscii(std::string("https://github.com/") + FACET_REPO_OWNER + "/" + FACET_REPO_NAME + "/releases/download/");
}

std::string expectedDownloadPathPrefix() {
    return lowerAscii(std::string("/") + FACET_REPO_OWNER + "/" + FACET_REPO_NAME + "/releases/download/");
}

bool hasControlOrSpace(std::string_view s) {
    for (unsigned char c : s)
        if (c <= 0x20 || c == 0x7f) return true;
    return false;
}

bool hasPathTraversal(std::string_view lowerPath) {
    return lowerPath.find("..") != std::string_view::npos || lowerPath.find("%2e") != std::string_view::npos ||
           lowerPath.find('\\') != std::string_view::npos || lowerPath.find("%5c") != std::string_view::npos;
}

bool isAllowedAssetUrl(const std::string& url) {
    if (hasControlOrSpace(url)) return false;
    std::string low = lowerAscii(url);
    if (hasPathTraversal(low)) return false;
    return low.starts_with(expectedDownloadPrefix());
}

struct ParsedUrl {
    std::wstring host;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    std::wstring target;
};

std::optional<ParsedUrl> parseHttpsUrl(const std::string& url) {
    if (hasControlOrSpace(url)) return std::nullopt;
    std::wstring wurl = widen(url);
    if (wurl.empty()) return std::nullopt;
    wchar_t host[256]{};
    wchar_t path[2048]{};
    wchar_t extra[2048]{};
    wchar_t user[64]{};
    wchar_t pass[64]{};
    URL_COMPONENTSW uc{sizeof(uc)};
    uc.lpszHostName = host;
    uc.dwHostNameLength = DWORD(std::size(host));
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = DWORD(std::size(path));
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = DWORD(std::size(extra));
    uc.lpszUserName = user;
    uc.dwUserNameLength = DWORD(std::size(user));
    uc.lpszPassword = pass;
    uc.dwPasswordLength = DWORD(std::size(pass));
    if (!WinHttpCrackUrl(wurl.c_str(), DWORD(wurl.size()), 0, &uc)) return std::nullopt;
    if (uc.nScheme != INTERNET_SCHEME_HTTPS || uc.nPort != INTERNET_DEFAULT_HTTPS_PORT || uc.dwHostNameLength == 0 ||
        uc.dwUserNameLength != 0 || uc.dwPasswordLength != 0)
        return std::nullopt;
    std::wstring target(path, uc.dwUrlPathLength);
    target.append(extra, uc.dwExtraInfoLength);
    if (auto frag = target.find(L'#'); frag != std::wstring::npos) target.erase(frag);
    if (target.empty()) target = L"/";
    return ParsedUrl{std::wstring(host, uc.dwHostNameLength), uc.nPort, std::move(target)};
}

bool isAllowedHost(const std::wstring& host, const std::wstring& target, bool apiMode) {
    std::wstring h = lowerWide(host);
    if (apiMode) return h == L"api.github.com";
    if (h == L"github.com") {
        std::string path = lowerAscii(narrow(target));
        return !hasPathTraversal(path) && path.starts_with(expectedDownloadPathPrefix());
    }
    return h == L"objects.githubusercontent.com" || h == L"release-assets.githubusercontent.com" ||
           h == L"github-releases.githubusercontent.com";
}

struct HttpResponse {
    TrackedSession session;
    Handle conn;
    Handle req;
    DWORD status = 0;
    int64_t contentLength = -1;
};

bool isStopping();

bool openHttps(HttpResponse& r, const std::string& initialUrl, bool apiMode, int timeoutMs, DWORD& outStatus) {
    outStatus = 0;
    std::wstring ua = L"FacetLoader/" + widen(FACET_VERSION);
    if (!r.session.open(ua)) {
        if (!isStopping()) loaderlog::error(std::format("updater: WinHttpOpen failed ({})", GetLastError()));
        return false;
    }
    WinHttpSetTimeouts(r.session.h, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(r.session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(r.session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }

    std::string url = initialUrl;
    for (int hop = 0; hop < 6; hop++) {
        auto parsed = parseHttpsUrl(url);
        if (!parsed) {
            loaderlog::error("updater: rejected non-https or malformed URL");
            return false;
        }
        if (!isAllowedHost(parsed->host, parsed->target, apiMode && hop == 0)) {
            loaderlog::error("updater: blocked disallowed host");
            return false;
        }

        Handle conn(WinHttpConnect(r.session.h, parsed->host.c_str(), parsed->port, 0));
        if (!conn) {
            loaderlog::error(std::format("updater: WinHttpConnect failed ({})", GetLastError()));
            return false;
        }
        Handle req(WinHttpOpenRequest(conn.h, L"GET", parsed->target.c_str(), nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
        if (!req) {
            loaderlog::error(std::format("updater: WinHttpOpenRequest failed ({})", GetLastError()));
            return false;
        }

        // follow redirects manually so every hop is checked for https and allowed GitHub hosts
        DWORD noRedirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!WinHttpSetOption(req.h, WINHTTP_OPTION_REDIRECT_POLICY, &noRedirect, sizeof(noRedirect))) {
            loaderlog::error(std::format("updater: failed to disable automatic redirects ({})", GetLastError()));
            return false;
        }
        DWORD disable = WINHTTP_DISABLE_COOKIES;
        WinHttpSetOption(req.h, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable));

        const wchar_t* headers = apiMode && hop == 0 ? L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n"
                                                     : L"Accept: application/octet-stream\r\n";
        if (!WinHttpSendRequest(req.h, headers, DWORD(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(req.h, nullptr)) {
            loaderlog::error(std::format("updater: request failed ({})", GetLastError()));
            return false;
        }

        DWORD status = 0;
        DWORD sz = sizeof(status);
        WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &sz, WINHTTP_NO_HEADER_INDEX);
        outStatus = status;

        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            if (apiMode) {
                loaderlog::error(std::format("updater: unexpected redirect on API ({})", status));
                return false;
            }
            DWORD locBytes = 0;
            WinHttpQueryHeaders(req.h, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &locBytes,
                                WINHTTP_NO_HEADER_INDEX);
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || locBytes == 0 || locBytes > 8192) {
                loaderlog::error("updater: redirect without valid location");
                return false;
            }
            std::wstring loc(locBytes / sizeof(wchar_t), L'\0');
            if (!WinHttpQueryHeaders(req.h, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, loc.data(), &locBytes,
                                     WINHTTP_NO_HEADER_INDEX))
                return false;
            while (!loc.empty() && loc.back() == L'\0') loc.pop_back();
            url = narrow(loc);
            continue;
        }

        if (status != 200) {
            loaderlog::warn(std::format("updater: HTTP status {}", status));
            return false;
        }

        r.conn = std::move(conn);
        r.req = std::move(req);
        r.status = status;
        wchar_t len[32]{};
        sz = sizeof(len);
        if (WinHttpQueryHeaders(r.req.h, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, len, &sz,
                                WINHTTP_NO_HEADER_INDEX))
            r.contentLength = _wtoi64(len);
        return true;
    }

    loaderlog::error("updater: too many redirects");
    return false;
}

bool readBody(HttpResponse& r, const std::function<bool(const char*, size_t)>& sink) {
    std::array<char, 16384> buf;
    for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(r.req.h, buf.data(), DWORD(buf.size()), &got)) return false;
        if (got == 0) break;
        if (!sink(buf.data(), got)) return false;
    }
    return true;
}

std::optional<std::string> httpsGetText(const std::string& url, bool apiMode, size_t maxBytes, int timeoutMs) {
    HttpResponse r;
    DWORD status = 0;
    if (!openHttps(r, url, apiMode, timeoutMs, status)) return std::nullopt;
    if (r.contentLength > 0 && uint64_t(r.contentLength) > maxBytes) return std::nullopt;
    std::string out;
    bool ok = readBody(r, [&](const char* data, size_t n) {
        if (out.size() + n > maxBytes) return false;
        out.append(data, n);
        return true;
    });
    if (!ok) return std::nullopt;
    if (r.contentLength >= 0 && int64_t(out.size()) != r.contentLength) return std::nullopt;
    return out;
}

bool httpsDownloadFile(const std::string& url, const fs::path& dest, uint64_t maxBytes,
                       const std::function<void(float)>& onProgress, const std::function<bool()>& cancelled) {
    HttpResponse r;
    DWORD status = 0;
    if (!openHttps(r, url, false, 20000, status)) return false;
    if (r.contentLength > 0 && uint64_t(r.contentLength) > maxBytes) return false;

    std::ofstream out(dest, std::ios::binary | std::ios::trunc);
    if (!out) return false;

    uint64_t total = 0;
    bool ok = readBody(r, [&](const char* data, size_t n) {
        if (cancelled && cancelled()) return false;
        if (total > maxBytes || n > maxBytes - total) return false;
        out.write(data, std::streamsize(n));
        if (!out) return false;
        total += n;
        if (onProgress && r.contentLength > 0) onProgress(std::clamp(float(double(total) / double(r.contentLength)), 0.f, 1.f));
        return true;
    });
    out.flush();
    out.close();
    ok = ok && bool(out) && total > 0 && (r.contentLength < 0 || int64_t(total) == r.contentLength);
    if (!ok) {
        std::error_code ec;
        fs::remove(dest, ec);
    }
    return ok;
}

std::string sha256File(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return {};

    DWORD objLen = 0, got = 0;
    std::string result;
    if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &got, 0) >= 0) {
        std::vector<unsigned char> obj(objLen);
        if (BCryptCreateHash(alg, &hash, obj.data(), objLen, nullptr, 0, 0) >= 0) {
            std::array<unsigned char, 65536> buf;
            bool ok = true;
            while (in) {
                in.read(reinterpret_cast<char*>(buf.data()), std::streamsize(buf.size()));
                auto n = in.gcount();
                if (n > 0 && BCryptHashData(hash, buf.data(), ULONG(n), 0) < 0) {
                    ok = false;
                    break;
                }
            }
            if (ok && !in.bad()) {
                unsigned char digest[32]{};
                if (BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0) {
                    static constexpr char hex[] = "0123456789abcdef";
                    result.reserve(64);
                    for (unsigned char b : digest) {
                        result.push_back(hex[b >> 4]);
                        result.push_back(hex[b & 0xf]);
                    }
                }
            }
            BCryptDestroyHash(hash);
        }
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return result;
}

std::string parseExpectedHash(const std::string& sumsText, std::string_view fileName) {
    std::string_view text = sumsText;
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
        text.remove_prefix(3);
    std::istringstream ss{std::string(text)};
    std::string line;
    std::string matched;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream entry(line);
        std::string hash, name;
        if (!(entry >> hash >> name)) continue;
        if (!name.empty() && name[0] == '*') name.erase(0, 1);
        if (name != fileName) continue;
        if (hash.size() != 64 || hash.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return {};
        std::string lower = lowerAscii(hash);
        if (!matched.empty() && matched != lower) return {};
        matched = std::move(lower);
    }
    return matched;
}

std::optional<Release> parseReleaseJson(const std::string& body) {
    try {
        json j = json::parse(body, nullptr, false);
        if (j.is_discarded() || !j.is_object()) return std::nullopt;
        if (j.contains("draft") && (!j["draft"].is_boolean() || j["draft"].get<bool>())) return std::nullopt;
        if (j.contains("prerelease") && (!j["prerelease"].is_boolean() || j["prerelease"].get<bool>())) return std::nullopt;
        if (!j.contains("tag_name") || !j["tag_name"].is_string()) return std::nullopt;
        if (!j.contains("assets") || !j["assets"].is_array()) return std::nullopt;

        Release r;
        r.tag = j["tag_name"].get<std::string>();
        if (parseParts(r.tag).empty()) return std::nullopt;
        r.version = coreVersion(r.tag);

        for (const auto& a : j["assets"]) {
            if (!a.is_object() || !a.contains("name") || !a["name"].is_string() ||
                !a.contains("browser_download_url") || !a["browser_download_url"].is_string())
                continue;
            std::string name = a["name"].get<std::string>();
            std::string url = a["browser_download_url"].get<std::string>();
            if (!isAllowedAssetUrl(url)) continue;
            if (name == "Facet.dll") r.dllUrl = url;
            else if (name == "FacetLoader.exe") r.loaderUrl = url;
            else if (name == "SHA256SUMS.txt" || (r.sumsUrl.empty() && name == "checksums.txt")) r.sumsUrl = url;
        }
        if (r.dllUrl.empty() || r.loaderUrl.empty() || r.sumsUrl.empty()) return std::nullopt;
        return r;
    } catch (const json::exception&) {
        return std::nullopt;
    }
}

bool isDllLocked(const fs::path& dllPath) {
    auto st = worker::status();
    if (st.facet || st.phase == worker::Phase::injecting) return true;
    std::error_code ec;
    bool exists = fs::exists(dllPath, ec);
    if (ec) return true;
    if (!exists) return false;
    HANDLE h = CreateFileW(dllPath.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        return err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION || err == ERROR_ACCESS_DENIED;
    }
    CloseHandle(h);
    return false;
}

void removeDirectoryQuiet(const fs::path& dir) {
    std::error_code ec;
    fs::remove_all(dir, ec);
}

void setFailed(const char* errText, std::string_view logDetail) {
    loaderlog::error(logDetail);
    worker::setUpdatePending(false);
    std::scoped_lock g(lock);
    current.state = State::failed;
    current.progress = 0.f;
    current.error = errText;
}

bool isStopping() {
    std::scoped_lock g(lock);
    return quit;
}

void runUpdate(const Release& rel) {
    loaderlog::info(std::format("updater: starting update {} -> {}", FACET_VERSION, rel.version));
    worker::setUpdatePending(true);
    {
        std::scoped_lock g(lock);
        current.state = State::downloading;
        current.progress = 0.f;
        current.error.clear();
    }

    fs::path staging = selfExe.parent_path() / L".facet-update";
    removeDirectoryQuiet(staging);
    std::error_code ec;
    fs::create_directories(staging, ec);
    if (ec || !fs::is_directory(staging, ec)) {
        setFailed("Could not write update files.", "updater: failed to create staging directory");
        return;
    }

    fs::path stagedDll = staging / L"Facet.dll";
    fs::path stagedExe = staging / L"FacetLoader.exe";
    fs::remove(stagedDll, ec);
    fs::remove(stagedExe, ec);

    auto sums = httpsGetText(rel.sumsUrl, false, 64 * 1024, 15000);
    if (!sums) {
        removeDirectoryQuiet(staging);
        if (!isStopping()) setFailed("Download failed.", "updater: failed to download SHA256SUMS.txt");
        else worker::setUpdatePending(false);
        return;
    }
    std::string wantDll = parseExpectedHash(*sums, "Facet.dll");
    std::string wantExe = parseExpectedHash(*sums, "FacetLoader.exe");
    if (wantDll.empty() || wantExe.empty()) {
        removeDirectoryQuiet(staging);
        setFailed("Release is incomplete.", "updater: SHA256SUMS.txt missing Facet.dll or FacetLoader.exe entry");
        return;
    }

    auto setProg = [](float p) {
        std::scoped_lock g(lock);
        current.progress = p;
    };

    if (!httpsDownloadFile(rel.dllUrl, stagedDll, 64ull << 20, [&](float p) { setProg(p * 0.5f); }, isStopping)) {
        removeDirectoryQuiet(staging);
        if (!isStopping()) setFailed("Download failed.", "updater: failed to download Facet.dll");
        return;
    }
    if (sha256File(stagedDll) != wantDll) {
        removeDirectoryQuiet(staging);
        setFailed("Checksum mismatch.", "updater: Facet.dll SHA256 mismatch");
        return;
    }
    std::string stagedDllVer = fileVersion(stagedDll);
    if (stagedDllVer != rel.version) {
        removeDirectoryQuiet(staging);
        setFailed("Update version mismatch.",
                  std::format("updater: staged Facet.dll version '{}' does not match release '{}'", stagedDllVer, rel.version));
        return;
    }

    if (!httpsDownloadFile(rel.loaderUrl, stagedExe, 64ull << 20, [&](float p) { setProg(0.5f + p * 0.5f); }, isStopping)) {
        removeDirectoryQuiet(staging);
        if (!isStopping()) setFailed("Download failed.", "updater: failed to download FacetLoader.exe");
        return;
    }
    if (sha256File(stagedExe) != wantExe) {
        removeDirectoryQuiet(staging);
        setFailed("Checksum mismatch.", "updater: FacetLoader.exe SHA256 mismatch");
        return;
    }
    std::string stagedExeVer = fileVersion(stagedExe);
    if (stagedExeVer != rel.version) {
        removeDirectoryQuiet(staging);
        setFailed("Update version mismatch.",
                  std::format("updater: staged FacetLoader.exe version '{}' does not match release '{}'", stagedExeVer, rel.version));
        return;
    }

    loaderlog::info(std::format("updater: staged and verified {} (Facet.dll + FacetLoader.exe)", rel.tag));

    // wait until Facet.dll is no longer loaded in Minecraft or locked by the OS; touch neither file until then
    if (isDllLocked(targetDll)) {
        loaderlog::info("updater: Facet.dll is locked, waiting for unload or game exit");
        {
            std::scoped_lock g(lock);
            current.state = State::waitingForUnload;
            current.progress = 1.f;
        }
        int nonGameRetries = 0;
        for (;;) {
            {
                std::unique_lock g(lock);
                wake.wait_for(g, std::chrono::milliseconds(400), [] { return quit; });
                if (quit) {
                    removeDirectoryQuiet(staging);
                    worker::setUpdatePending(false);
                    loaderlog::info("updater: cancelled while waiting for Facet.dll unlock");
                    return;
                }
            }
            if (!isDllLocked(targetDll)) break;
            auto st = worker::status();
            if (!st.game && !st.facet) {
                if (++nonGameRetries >= 15) {
                    removeDirectoryQuiet(staging);
                    setFailed("Could not replace files.", "updater: Facet.dll stays locked while game is not running");
                    return;
                }
            } else {
                nonGameRetries = 0;
            }
        }
    }

    {
        std::scoped_lock g(lock);
        current.state = State::applying;
    }

    // re-verify staged files right before the atomic swap
    if (sha256File(stagedDll) != wantDll || sha256File(stagedExe) != wantExe) {
        removeDirectoryQuiet(staging);
        setFailed("Checksum mismatch.", "updater: staged files changed before swap");
        return;
    }

    fs::path dllOld = targetDll;
    dllOld += L".old";
    fs::path exeOld = selfExe;
    exeOld += L".old";
    DeleteFileW(dllOld.c_str());
    DeleteFileW(exeOld.c_str());

    ec.clear();
    bool dllExisted = fs::exists(targetDll, ec);
    if (ec) {
        removeDirectoryQuiet(staging);
        setFailed("Could not replace files.", "updater: failed to check target Facet.dll");
        return;
    }

    auto moveRetry = [](const fs::path& src, const fs::path& dst, DWORD& errOut) {
        errOut = ERROR_SUCCESS;
        for (int i = 0; i < 5; i++) {
            if (MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
            errOut = GetLastError();
            if (errOut != ERROR_SHARING_VIOLATION && errOut != ERROR_ACCESS_DENIED) break;
            Sleep(200);
        }
        return false;
    };

    DWORD lastErr = ERROR_SUCCESS;
    bool movedOldDll = !dllExisted || moveRetry(targetDll, dllOld, lastErr);
    if (!movedOldDll) {
        removeDirectoryQuiet(staging);
        setFailed("Could not replace files.", std::format("updater: moving old Facet.dll failed ({})", lastErr));
        return;
    }

    auto rollbackDll = [&] {
        if (dllExisted) {
            DWORD rbErr = ERROR_SUCCESS;
            if (!moveRetry(dllOld, targetDll, rbErr))
                loaderlog::error(std::format("updater: rollback of Facet.dll failed ({})", rbErr));
        } else {
            DeleteFileW(targetDll.c_str());
        }
    };

    if (!moveRetry(stagedDll, targetDll, lastErr)) {
        rollbackDll();
        removeDirectoryQuiet(staging);
        setFailed("Could not replace files.", std::format("updater: moving new Facet.dll failed ({})", lastErr));
        return;
    }

    inject::grant(targetDll);

    if (!moveRetry(selfExe, exeOld, lastErr)) {
        rollbackDll();
        removeDirectoryQuiet(staging);
        setFailed("Could not replace files.", std::format("updater: moving old FacetLoader.exe failed ({})", lastErr));
        return;
    }

    auto rollbackAll = [&] {
        DWORD rbErr = ERROR_SUCCESS;
        if (!moveRetry(exeOld, selfExe, rbErr))
            loaderlog::error(std::format("updater: rollback of FacetLoader.exe failed ({})", rbErr));
        rollbackDll();
    };

    if (!moveRetry(stagedExe, selfExe, lastErr)) {
        rollbackAll();
        removeDirectoryQuiet(staging);
        setFailed("Could not replace files.", std::format("updater: moving new FacetLoader.exe failed ({})", lastErr));
        return;
    }

    std::wstring cmd = L"\"" + selfExe.wstring() + L"\" --updated " + std::to_wstring(GetCurrentProcessId()) + L" " +
                       widen(rel.version);
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(selfExe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        selfExe.parent_path().c_str(), &si, &pi)) {
        DWORD err = GetLastError();
        rollbackAll();
        removeDirectoryQuiet(staging);
        setFailed("Could not restart loader.", std::format("updater: restarting new FacetLoader.exe failed ({})", err));
        return;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    loaderlog::info(std::format("updater: swapped to {}, restarting", rel.tag));
    restartFlag.store(true);
    HWND w = nullptr;
    {
        std::scoped_lock g(lock);
        w = ownerWindow;
    }
    if (w) PostMessageW(w, WM_CLOSE, 0, 0);
}

void runThread() {
    loaderlog::info(std::format("updater: checking latest release (current {})", FACET_VERSION));
    {
        std::scoped_lock g(lock);
        current.state = State::checking;
    }

    auto body = httpsGetText(latestApiUrl(), true, 512 * 1024, 10000);
    if (body) {
        if (auto rel = parseReleaseJson(*body); rel && isNewer(rel->tag, FACET_VERSION)) {
            loaderlog::info(std::format("updater: found newer release {}", rel->tag));
            std::scoped_lock g(lock);
            found = rel;
            current.state = State::available;
            current.tag = rel->tag;
            current.version = rel->version;
        } else {
            loaderlog::info("updater: already up to date");
            std::scoped_lock g(lock);
            current.state = State::idle;
        }
    } else {
        loaderlog::warn("updater: release check did not succeed");
        std::scoped_lock g(lock);
        current.state = State::idle;
    }

    for (;;) {
        std::optional<Release> todo;
        {
            std::unique_lock g(lock);
            wake.wait(g, [] { return quit || beginRequested; });
            if (quit) return;
            beginRequested = false;
            todo = found;
        }
        if (todo) {
            runUpdate(*todo);
            if (restartFlag.load()) return;
        }
    }
}

}

void waitForProcess(DWORD waitedPid) {
    if (waitedPid == 0) return;
    if (HANDLE old = OpenProcess(SYNCHRONIZE, FALSE, waitedPid)) {
        WaitForSingleObject(old, 10000);
        CloseHandle(old);
    }
}

void cleanupAfterStart(const fs::path& exePath, const fs::path& dllPath, const std::string& expectedVersion) {
    fs::path exeOld = exePath;
    exeOld += L".old";
    fs::path dllOld = dllPath;
    dllOld += L".old";
    fs::path staging = exePath.parent_path() / L".facet-update";

    for (int i = 0; i < 20; i++) {
        std::error_code ec;
        bool exeGone = !fs::exists(exeOld, ec) || DeleteFileW(exeOld.c_str());
        bool dllGone = !fs::exists(dllOld, ec) || DeleteFileW(dllOld.c_str());
        if (exeGone && dllGone) break;
        Sleep(100);
    }
    removeDirectoryQuiet(staging);

    if (!expectedVersion.empty()) {
        std::string dllVer = fileVersion(dllPath);
        if (coreVersion(FACET_VERSION) == expectedVersion && dllVer == expectedVersion)
            loaderlog::info(std::format("updater: update to {} verified (loader {}, dll {})", expectedVersion, FACET_VERSION, dllVer));
        else
            loaderlog::error(std::format("updater: post-update version mismatch (expected {}, loader {}, dll {})",
                                         expectedVersion, FACET_VERSION, dllVer));
    }
}

void start(const fs::path& exePath, const fs::path& dllPath, HWND window) {
    {
        std::scoped_lock g(sessionLock);
        sessionAborted = false;
        activeSession = nullptr;
    }
    {
        std::scoped_lock g(lock);
        selfExe = exePath;
        targetDll = dllPath;
        ownerWindow = window;
        quit = false;
        beginRequested = false;
        current = {};
        found.reset();
    }
    restartFlag.store(false);
    workerThread = std::thread(runThread);
}

void detachWindow() {
    std::scoped_lock g(lock);
    ownerWindow = nullptr;
}

void stop() {
    {
        std::scoped_lock g(lock);
        quit = true;
        ownerWindow = nullptr;
    }
    abortActiveHttp();
    wake.notify_all();
    if (workerThread.joinable()) workerThread.join();
}

void begin() {
    {
        std::scoped_lock g(lock);
        if (!found) return;
        if (current.state != State::available && current.state != State::failed) return;
        current.state = State::downloading;
        current.progress = 0.f;
        current.error.clear();
        beginRequested = true;
    }
    worker::setUpdatePending(true);
    wake.notify_all();
}

void dismiss() {
    std::scoped_lock g(lock);
    if (current.state == State::available || current.state == State::failed) {
        current.state = State::dismissed;
        current.error.clear();
    }
}

Status status() {
    std::scoped_lock g(lock);
    return current;
}

bool pending() {
    std::scoped_lock g(lock);
    return current.state == State::downloading || current.state == State::waitingForUnload ||
           current.state == State::applying;
}

bool restartRequested() { return restartFlag.load(); }

std::string fileVersion(const fs::path& file) {
    std::wstring path = file.wstring();
    DWORD handle = 0;
    DWORD bytes = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (!bytes) return {};
    std::vector<char> data(bytes);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT len = 0;
    if (!GetFileVersionInfoW(path.c_str(), 0, bytes, data.data()) ||
        !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &len) || !info || len < sizeof(VS_FIXEDFILEINFO))
        return {};
    return std::format("{}.{}.{}", HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS), HIWORD(info->dwFileVersionLS));
}

bool versionsMatch(const fs::path& dllPath) {
    std::string expected = coreVersion(FACET_VERSION);
    if (expected.empty()) return false;
    std::string dllVer = fileVersion(dllPath);
    return !dllVer.empty() && dllVer == expected;
}

}
