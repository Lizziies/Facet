#include "Payload.hpp"
#include "Log.hpp"

#include <windows.h>
#include <shlobj.h>

#include <cstdint>
#include <format>
#include <fstream>
#include <string_view>
#include <vector>

#ifndef FACET_VERSION
#define FACET_VERSION "dev"
#endif

namespace fs = std::filesystem;

namespace payload {

namespace {

std::string_view embedded() {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(10), RT_RCDATA);
    if (!res) return {};
    HGLOBAL data = LoadResource(nullptr, res);
    DWORD size = SizeofResource(nullptr, res);
    if (!data || !size) return {};
    return {static_cast<const char*>(LockResource(data)), size};
}

uint32_t fnv1a(std::string_view bytes) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (unsigned char c : bytes) h = (h ^ c) * 0x100000001b3ull;
    return uint32_t(h ^ (h >> 32));
}

fs::path binDir() {
    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) return {};
    fs::path dir = fs::path(local) / L"Facet" / L"bin";
    CoTaskMemFree(local);
    return dir;
}

bool sameBytes(const fs::path& file, std::string_view bytes) {
    std::error_code ec;
    auto size = fs::file_size(file, ec);
    if (ec || size != bytes.size()) return false;
    std::ifstream in(file, std::ios::binary);
    std::vector<char> data(bytes.size());
    return in.read(data.data(), std::streamsize(data.size())) && std::string_view(data.data(), data.size()) == bytes;
}

DWORD write(const fs::path& file, std::string_view bytes) {
    fs::path temp = file;
    temp += L".tmp";
    DWORD err = ERROR_SUCCESS;
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), std::streamsize(bytes.size()));
        out.close();
        if (!out) err = ERROR_WRITE_FAULT;
    }
    if (!err && !MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) err = GetLastError();
    if (err) {
        std::error_code ec;
        fs::remove(temp, ec);
    }
    return err;
}

}

fs::path unpack() {
    auto bytes = embedded();
    if (bytes.empty()) return {};
    fs::path root = binDir();
    if (root.empty()) return {};
    fs::path dir = root / std::format("{}-{:08x}", FACET_VERSION, fnv1a(bytes));
    fs::path dll = dir / L"Facet.dll";
    if (sameBytes(dll, bytes)) return dll;
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (DWORD err = write(dll, bytes)) {
        loaderlog::error(std::format("unpacking Facet.dll failed ({})", err));
        return {};
    }
    loaderlog::info(std::format("unpacked Facet.dll ({} KB)", bytes.size() / 1024));
    return dll;
}

void prune(const fs::path& keep) {
    fs::path root = binDir();
    if (root.empty() || keep.parent_path().parent_path() != root) return;
    std::vector<fs::path> old;
    std::error_code ec;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
        if (it->path() != keep.parent_path()) old.push_back(it->path());
    for (auto& p : old) fs::remove_all(p, ec);
}

}
