#include "Log.hpp"
#include "Paths.hpp"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <fstream>
#include <mutex>
#include <utility>
#include <vector>

namespace logger {

// Only the client worker owns the stream and the drain buffer. Producers never wait for disk
// or for another producer. Under pressure, drop diagnostics rather than stall a game thread.
static constexpr size_t maxPending = 512;
static constexpr size_t maxMessage = 2048;
static std::ofstream file;
static std::mutex lock;
static std::vector<std::string> pending, batch;
static std::atomic<bool> accepting{false};
static std::atomic<unsigned> dropped{0};
static thread_local bool busy = false;
static std::atomic<void (*)(std::string_view)> watcher{nullptr};

struct Reset {
    ~Reset() { busy = false; }
};

void open() {
    auto dir = paths::root();
    std::error_code ec;
    // a crash is often followed by a restart or two before anyone looks, so the last five sessions stay
    auto older = [&](int n) { return dir / (n == 1 ? std::wstring(L"previous.log") : std::format(L"previous-{}.log", n)); };
    for (int n = 5; n > 1; n--) std::filesystem::rename(older(n - 1), older(n), ec);
    std::filesystem::rename(dir / L"latest.log", older(1), ec);
    file.open(dir / L"latest.log", std::ios::out | std::ios::trunc);
    pending.reserve(maxPending);
    batch.reserve(maxPending);
    accepting.store(true, std::memory_order_release);
}

void flush() {
    if (busy) return;
    busy = true;
    Reset reset;
    {
        std::scoped_lock g(lock);
        batch.swap(pending);
    }
    const auto lost = dropped.exchange(0, std::memory_order_relaxed);
    if (batch.empty() && !lost) return;
    const auto seen = watcher.load(std::memory_order_acquire);
    for (const auto& line : batch) {
        if (file.is_open()) file << line;
        OutputDebugStringA(line.c_str());
        if (seen) seen(line);
    }
    if (lost) {
        auto line = std::format("[warn] {} log messages dropped to avoid blocking gameplay\n", lost);
        if (file.is_open()) file << line;
        OutputDebugStringA(line.c_str());
    }
    if (file.is_open()) file.flush();
    batch.clear();
}

void close() {
    {
        std::scoped_lock g(lock);
        accepting.store(false, std::memory_order_release);
    }
    flush();
    file.close();
}

void write(std::string_view level, std::string_view msg) {
    // A fault handler can call the logger recursively; do not enter a lock twice.
    if (busy || !accepting.load(std::memory_order_acquire)) return;
    busy = true;
    Reset reset;
    auto now = std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now());
    auto line = std::format("[{:%H:%M:%S}] [{}] {}\n", now, level, msg.substr(0, maxMessage));
    std::unique_lock g(lock, std::try_to_lock);
    if (!g.owns_lock()) {
        dropped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (!accepting.load(std::memory_order_relaxed)) return;
    if (pending.size() >= maxPending) {
        dropped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    pending.push_back(std::move(line));
}

void watch(void (*fn)(std::string_view)) { watcher.store(fn, std::memory_order_release); }

std::string narrow(std::wstring_view w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring widen(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
    return out;
}

}
