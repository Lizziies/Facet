#include "Clipboard.hpp"
#include "Log.hpp"

#include <windows.h>

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <cwchar>
#include <mutex>
#include <optional>

namespace clip {

namespace {

constexpr size_t mostChars = 65536;

std::mutex lock;
std::optional<std::string> queued;
std::string held;
DWORD heldSeq = 0;
std::atomic<unsigned> changes{0};

void hold(std::string next) {
    if (next == held) return;
    held = std::move(next);
    changes++;
}
int writeTries = 0;

bool write(const std::string& text) {
    std::wstring w = logger::widen(text);
    if (!OpenClipboard(nullptr)) return false;
    EmptyClipboard();
    bool ok = false;
    if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t))) {
        if (auto* p = static_cast<wchar_t*>(GlobalLock(g))) {
            std::wmemcpy(p, w.c_str(), w.size() + 1);
            GlobalUnlock(g);
            ok = SetClipboardData(CF_UNICODETEXT, g) != nullptr;
        }
        if (!ok) GlobalFree(g);
    }
    CloseClipboard();
    return ok;
}

std::optional<std::string> read() {
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return std::string();
    if (!OpenClipboard(nullptr)) return std::nullopt;
    std::string out;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        size_t room = GlobalSize(h) / sizeof(wchar_t);
        if (auto* p = static_cast<const wchar_t*>(GlobalLock(h))) {
            if (room <= mostChars) out = logger::narrow({p, wcsnlen(p, room)});
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return out;
}

}

void put(std::string text) {
    std::scoped_lock g(lock);
    queued = std::move(text);
    writeTries = 0;
}

std::string text() {
    std::scoped_lock g(lock);
    return held;
}

unsigned version() { return changes.load(); }

void tick(bool menuOpen) {
    std::optional<std::string> next;
    {
        std::scoped_lock g(lock);
        next = queued;
    }
    if (next) {
        bool done = write(*next);
        std::scoped_lock g(lock);
        // another program may hold the clipboard open for a moment; a few tries, then the copy is dropped
        if (done || ++writeTries >= 20) queued.reset();
        if (done) {
            hold(*next);
            heldSeq = 0;
        }
    }
    if (!menuOpen) {
        std::scoped_lock g(lock);
        hold({});
        heldSeq = 0;
        return;
    }
    DWORD seq = GetClipboardSequenceNumber();
    {
        std::scoped_lock g(lock);
        if (seq == heldSeq) return;
    }
    auto now = read();
    if (!now) return;
    std::scoped_lock g(lock);
    hold(std::move(*now));
    heldSeq = seq;
}

void install() {
    auto& io = ImGui::GetPlatformIO();
    io.Platform_SetClipboardTextFn = [](ImGuiContext*, const char* t) { put(t ? t : ""); };
    io.Platform_GetClipboardTextFn = [](ImGuiContext*) -> const char* {
        static std::string shown;
        shown = text();
        return shown.c_str();
    };
}

}
