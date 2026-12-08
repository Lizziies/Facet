#include "Log.hpp"

#include <windows.h>
#include <shlobj.h>

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>

namespace fs = std::filesystem;

namespace loaderlog {

namespace {

std::mutex lock;
std::ofstream file;

constexpr uintmax_t maxSize = 256 * 1024;

fs::path logDir() {
    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) return {};
    fs::path dir = fs::path(local) / L"Facet";
    CoTaskMemFree(local);
    return dir;
}

void write(std::string_view level, std::string_view msg) {
    auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    std::string line = std::format("[{:%Y-%m-%d %H:%M:%S}] [{}] {}\n", now, level, msg);
    std::scoped_lock g(lock);
    if (file.is_open()) {
        file << line;
        file.flush();
    }
}

}

void open() {
    auto dir = logDir();
    if (dir.empty()) return;
    std::error_code ec;
    fs::create_directories(dir, ec);
    fs::path current = dir / L"loader.log";
    fs::path previous = dir / L"loader.previous.log";
    auto size = fs::file_size(current, ec);
    if (!ec && size > maxSize) {
        fs::remove(previous, ec);
        fs::rename(current, previous, ec);
    }
    std::scoped_lock g(lock);
    file.open(current, std::ios::out | std::ios::app);
}

void close() {
    std::scoped_lock g(lock);
    if (file.is_open()) file.close();
}

void info(std::string_view msg) { write("INFO", msg); }
void warn(std::string_view msg) { write("WARN", msg); }
void error(std::string_view msg) { write("ERROR", msg); }

}
