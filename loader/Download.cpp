#include "Download.hpp"

#include <windows.h>
#include <winhttp.h>

#include <format>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;

namespace download {

namespace {

struct Handle {
    HINTERNET h = nullptr;
    explicit Handle(HINTERNET v = nullptr) : h(v) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() {
        if (h) WinHttpCloseHandle(h);
    }
};

std::wstring widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

uint64_t header(HINTERNET req, DWORD query) {
    wchar_t buf[64]{};
    DWORD size = sizeof(buf);
    if (!WinHttpQueryHeaders(req, query, WINHTTP_HEADER_NAME_BY_INDEX, buf, &size, WINHTTP_NO_HEADER_INDEX)) return 0;
    return _wcstoui64(buf, nullptr, 10);
}

DWORD status(HINTERNET req) {
    DWORD code = 0, size = sizeof(code);
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &size,
                        WINHTTP_NO_HEADER_INDEX);
    return code;
}

// a 416 answer names the file's size as "bytes */N"
bool wholeAlready(HINTERNET req, uint64_t have) {
    wchar_t buf[128]{};
    DWORD size = sizeof(buf);
    if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_RANGE, WINHTTP_HEADER_NAME_BY_INDEX, buf, &size, WINHTTP_NO_HEADER_INDEX)) return false;
    const wchar_t* slash = wcschr(buf, L'/');
    return slash && have && _wcstoui64(slash + 1, nullptr, 10) == have;
}

// one request from byte `from` on; 1 = whole, 0 = failed, -1 = the server wants a fresh start
int fetch(const URL_COMPONENTS& url, const std::wstring& host, const std::wstring& target, const fs::path& dest, uint64_t from,
          const Progress& progress, std::string& error, std::string& detail) {
    Handle session(WinHttpOpen(L"FacetLoader", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.h) {
        error = "Download failed";
        detail = std::format("WinHttpOpen failed ({})", GetLastError());
        return 0;
    }
    WinHttpSetTimeouts(session.h, 15000, 15000, 30000, 30000);
    Handle conn(WinHttpConnect(session.h, host.c_str(), url.nPort, 0));
    DWORD flags = url.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    Handle req(conn.h ? WinHttpOpenRequest(conn.h, L"GET", target.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags)
                      : nullptr);
    if (!req.h) {
        error = "Download failed";
        detail = std::format("could not open the request ({})", GetLastError());
        return 0;
    }
    std::wstring range = from ? std::format(L"Range: bytes={}-", from) : L"";
    if (!WinHttpSendRequest(req.h, from ? range.c_str() : WINHTTP_NO_ADDITIONAL_HEADERS, from ? DWORD(-1) : 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req.h, nullptr)) {
        error = "No connection to Microsoft's download server";
        detail = std::format("request failed ({})", GetLastError());
        return 0;
    }
    DWORD code = status(req.h);
    if (code == 416) return wholeAlready(req.h, from) ? 1 : -1;
    if (code != 200 && code != 206) {
        error = "Microsoft's download server refused the file";
        detail = std::format("http {}", code);
        return 0;
    }
    if (code == 200) from = 0;
    uint64_t total = header(req.h, WINHTTP_QUERY_CONTENT_LENGTH);
    if (total) total += from;

    ULARGE_INTEGER free{};
    std::error_code ec;
    fs::create_directories(dest.parent_path(), ec);
    if (total && GetDiskFreeSpaceExW(dest.parent_path().c_str(), &free, nullptr, nullptr) && free.QuadPart < total - from + (1ull << 30)) {
        error = "Not enough free disk space";
        detail = std::format("{} MB needed, {} MB free", (total - from) >> 20, free.QuadPart >> 20);
        return 0;
    }

    std::ofstream out(dest, std::ios::binary | (from ? std::ios::app : std::ios::trunc));
    if (!out) {
        error = "Could not write the download";
        detail = "the download file could not be opened";
        return 0;
    }
    std::vector<char> buf(1 << 20);
    uint64_t done = from;
    if (!progress(done, total)) return 0;
    for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(req.h, buf.data(), DWORD(buf.size()), &got)) {
            error = "The download broke off";
            detail = std::format("read failed after {} MB ({})", done >> 20, GetLastError());
            return 0;
        }
        if (!got) break;
        out.write(buf.data(), got);
        if (!out) {
            error = "Could not write the download";
            detail = "writing the download failed";
            return 0;
        }
        done += got;
        if (!progress(done, total)) return 0;
    }
    out.close();
    if (total && done != total) {
        error = "The download broke off";
        detail = std::format("got {} of {} bytes", done, total);
        return 0;
    }
    return 1;
}

}

bool file(const std::string& url, const fs::path& dest, const Progress& progress, std::string& error, std::string& detail) {
    std::wstring wide = widen(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = DWORD(-1);
    parts.dwUrlPathLength = DWORD(-1);
    parts.dwExtraInfoLength = DWORD(-1);
    if (!WinHttpCrackUrl(wide.c_str(), DWORD(wide.size()), 0, &parts) || !parts.lpszHostName) {
        error = "Download failed";
        detail = "bad download link";
        return false;
    }
    std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring target(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.lpszExtraInfo) target.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

    std::error_code ec;
    uint64_t from = fs::exists(dest, ec) ? fs::file_size(dest, ec) : 0;
    if (ec) from = 0;
    int r = fetch(parts, host, target, dest, from, progress, error, detail);
    if (r >= 0) return r == 1;
    // the partial file is as long as the server's or longer, so it can't be trusted
    fs::remove(dest, ec);
    return fetch(parts, host, target, dest, 0, progress, error, detail) == 1;
}

}
