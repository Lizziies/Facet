#include "Display.hpp"
#include "Input.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "ui/Theme.hpp"
#include "ui/Ui.hpp"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace display {

namespace {

constexpr UINT kDisplayMsg = WM_APP + 0x4610;
constexpr ULONGLONG kConfirmMs = 10000;

// Display and style changes can synchronously re-enter the window procedure. This lock is held across them, and the
// game's window thread may wait for its render thread there, so the render thread never takes it: everything the menu
// reads or asks for goes through `shared`, which is never held across a call into Windows.
std::recursive_mutex lock;
std::mutex shared;
std::atomic<uint64_t> displayEpoch{1};
std::atomic<uint64_t> cachedEpoch{0};
thread_local bool changingWindow = false;
thread_local int deferredFocus = -1;
struct WindowChange {
    HWND window;
    explicit WindowChange(HWND w) : window(w) { changingWindow = true; }
    ~WindowChange() {
        changingWindow = false;
        if (deferredFocus >= 0) {
            int focus = deferredFocus;
            deferredFocus = -1;
            if (IsWindow(window)) PostMessageW(window, kDisplayMsg, 1, focus);
        }
    }
};
// under `shared`
Request pending{};
bool hasPending = false;
Status published{};

// Window layout snapshot before any Display Changer modification.
bool windowSaved = false;
LONG_PTR savedStyle = 0;
LONG_PTR savedExStyle = 0;
WINDOWPLACEMENT savedPlacement{sizeof(WINDOWPLACEMENT)};

// Active monitor display-mode state.
bool modeActive = false;
bool suspended = false;
std::atomic<bool> confirmed{false};
std::atomic<bool> reapplyFocus{true};
std::wstring activeDevice;
DEVMODEW origMode{};
bool haveOrigMode = false;
int targetW = 0, targetH = 0, targetHz = 0, targetBpp = 0;
HWND lastWindow = nullptr;

// Confirmation dialog state (shared with render thread via atomics + lock).
std::atomic<bool> confirming{false};
std::atomic<ULONGLONG> confirmUntil{0};
std::atomic<int> confirmW{0}, confirmH{0}, confirmHz{0};

// Emergency lock-free copy for crash handler / DllMain detach.
std::atomic<bool> emergencyActive{false};
wchar_t emergencyDevice[64]{};

// External crash watchdog process (FacetLoader.exe --watch-display <pid> <device> <event>).
HANDLE watchStopEvent = nullptr;
HANDLE watchProc = nullptr;
std::atomic<bool> watchRunning{false};
std::atomic<uint32_t> watchSeq{0};
LPTOP_LEVEL_EXCEPTION_FILTER prevUef = nullptr;
bool uefInstalled = false;

// What the module's page lists, under `shared`. Facet's worker fills it while the page asks: listing the modes asks
// the driver and takes milliseconds.
std::vector<Monitor> cachedMons;
std::atomic<ULONGLONG> cacheAt{0};
std::atomic<ULONGLONG> pageAt{0};
constexpr ULONGLONG kCacheTtlMs = 1500;

std::filesystem::path markerPath() {
    const auto& root = paths::root();
    return root.empty() ? std::filesystem::path{} : root / L"display.active";
}

std::filesystem::path loaderPathFile() {
    const auto& root = paths::root();
    return root.empty() ? std::filesystem::path{} : root / L"loader.path";
}

void writeMarkerLocked(const std::wstring& dev) {
    auto p = markerPath();
    if (p.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!out) return;
    int n = WideCharToMultiByte(CP_UTF8, 0, dev.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string utf8;
    if (n > 1) {
        utf8.assign(size_t(n - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, dev.c_str(), -1, utf8.data(), n, nullptr, nullptr);
    }
    out << GetCurrentProcessId() << "\n" << utf8 << "\n";
}

void removeMarker() {
    auto p = markerPath();
    if (p.empty()) return;
    std::error_code ec;
    std::filesystem::remove(p, ec);
}

std::wstring readLoaderExe() {
    auto p = loaderPathFile();
    if (p.empty()) return {};
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    std::string line;
    std::getline(in, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    if (line.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, line.c_str(), -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring out(size_t(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, line.c_str(), -1, out.data(), n);
    std::error_code ec;
    return std::filesystem::exists(out, ec) ? out : std::wstring{};
}

void stopWatchdogLocked() {
    if (watchStopEvent) {
        SetEvent(watchStopEvent);
        CloseHandle(watchStopEvent);
        watchStopEvent = nullptr;
    }
    if (watchProc) {
        CloseHandle(watchProc);
        watchProc = nullptr;
    }
    watchRunning.store(false, std::memory_order_relaxed);
    removeMarker();
}

void startWatchdogLocked(const std::wstring& device) {
    stopWatchdogLocked();
    writeMarkerLocked(device);
    std::wstring loader = readLoaderExe();
    if (loader.empty()) return;

    uint32_t seq = watchSeq.fetch_add(1, std::memory_order_relaxed) + 1;
    std::wstring evtName = L"Local\\FacetDispStop_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(seq);
    HANDLE evt = CreateEventW(nullptr, TRUE, FALSE, evtName.c_str());
    if (!evt) return;

    std::wstring cmd = L"\"" + loader + L"\" --watch-display " + std::to_wstring(GetCurrentProcessId()) +
                       L" \"" + device + L"\" \"" + evtName + L"\"";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');
    if (CreateProcessW(loader.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        watchStopEvent = evt;
        watchProc = pi.hProcess;
        watchRunning.store(true, std::memory_order_relaxed);
        logger::info("display: crash watchdog armed");
    } else {
        CloseHandle(evt);
    }
}

// after every change, with `lock` held
void publishLocked() {
    Status s;
    s.modeActive = modeActive;
    s.suspended = suspended;
    s.w = targetW;
    s.h = targetH;
    s.hz = targetHz;
    s.nativeW = haveOrigMode ? int(origMode.dmPelsWidth) : 0;
    s.nativeH = haveOrigMode ? int(origMode.dmPelsHeight) : 0;
    std::scoped_lock g(shared);
    published = s;
}

LONG WINAPI displayUnhandledFilter(EXCEPTION_POINTERS* ep) {
    emergencyRestore();
    if (prevUef) return prevUef(ep);
    return EXCEPTION_CONTINUE_SEARCH;
}

void ensureUefLocked() {
    if (uefInstalled) return;
    prevUef = SetUnhandledExceptionFilter(displayUnhandledFilter);
    uefInstalled = true;
}

// Facet's code goes away with an unload, so the game's own filter goes back unless someone set another one since.
void removeUefLocked() {
    if (!uefInstalled) return;
    auto current = SetUnhandledExceptionFilter(prevUef);
    if (current != displayUnhandledFilter) SetUnhandledExceptionFilter(current);
    uefInstalled = false;
}

void setEmergencyLocked(bool on, const std::wstring& dev) {
    if (on) {
        size_t n = std::min(dev.size(), std::size(emergencyDevice) - 1);
        for (size_t i = 0; i < n; i++) emergencyDevice[i] = dev[i];
        emergencyDevice[n] = L'\0';
        emergencyActive.store(true, std::memory_order_release);
    } else {
        emergencyActive.store(false, std::memory_order_release);
    }
}

bool findMonitorByDevice(const std::wstring& dev, RECT& outRect) {
    struct Ctx {
        const std::wstring* dev;
        RECT rect{};
        bool found = false;
    } ctx{&dev};
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR hm, HDC, LPRECT, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(hm, &mi) && *c->dev == mi.szDevice) {
                c->rect = mi.rcMonitor;
                c->found = true;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    if (ctx.found) outRect = ctx.rect;
    return ctx.found;
}

bool revertMonitorLocked() {
    if (!modeActive && !emergencyActive.load(std::memory_order_acquire)) return true;
    const wchar_t* dev = activeDevice.empty() ? nullptr : activeDevice.c_str();
    LONG r = ChangeDisplaySettingsExW(dev, nullptr, nullptr, 0, nullptr);
    if (r != DISP_CHANGE_SUCCESSFUL && haveOrigMode) {
        DEVMODEW dm = origMode;
        dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
        r = ChangeDisplaySettingsExW(dev, &dm, nullptr, 0, nullptr);
    }
    modeActive = false;
    cacheAt = 0;
    setEmergencyLocked(false, {});
    stopWatchdogLocked();
    if (r == DISP_CHANGE_SUCCESSFUL) {
        logger::info("display: restored monitor resolution {}x{} @ {} Hz", origMode.dmPelsWidth, origMode.dmPelsHeight,
                     origMode.dmDisplayFrequency);
        return true;
    }
    logger::warn("display: monitor restore returned {}", r);
    return false;
}

void restoreWindowLocked(HWND w) {
    if (!windowSaved || !w || !IsWindow(w)) return;
    constexpr UINT flags = SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE;
    SetWindowLongPtrW(w, GWL_STYLE, savedStyle);
    SetWindowLongPtrW(w, GWL_EXSTYLE, savedExStyle);
    SetWindowPlacement(w, &savedPlacement);
    SetWindowPos(w, nullptr, 0, 0, 0, 0, flags | SWP_NOMOVE | SWP_NOSIZE);
    windowSaved = false;
    input::resetClipCache();
}

void saveWindowOnceLocked(HWND w) {
    if (windowSaved || !w || !IsWindow(w)) return;
    savedPlacement.length = sizeof(savedPlacement);
    if (!GetWindowPlacement(w, &savedPlacement)) return;
    savedStyle = GetWindowLongPtrW(w, GWL_STYLE);
    savedExStyle = GetWindowLongPtrW(w, GWL_EXSTYLE);
    windowSaved = true;
}

bool applyFullscreenLocked(HWND w, const std::wstring& device, int reqW, int reqH, int reqHz, int reqBpp, bool askConfirm) {
    if (!w || !IsWindow(w) || device.empty() || reqW < 640 || reqH < 480 || reqHz <= 0) return false;

    // Validate that the requested mode actually exists at this exact refresh rate & bpp.
    DEVMODEW matched{};
    bool found = false;
    for (DWORD i = 0;; i++) {
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        if (!EnumDisplaySettingsExW(device.c_str(), i, &dm, 0)) break;
        if (int(dm.dmPelsWidth) == reqW && int(dm.dmPelsHeight) == reqH &&
            int(dm.dmDisplayFrequency) == reqHz && int(dm.dmBitsPerPel) == reqBpp) {
            matched = dm;
            found = true;
            break;
        }
    }
    if (!found) {
        logger::warn("display: rejected {}x{} @ {} Hz (not supported at current refresh rate)", reqW, reqH, reqHz);
        return false;
    }

    // Snapshot the monitor's own mode before changing away from it. While Facet's mode is off that is the current one,
    // which the player may have changed since the last time.
    if (!haveOrigMode || !modeActive || activeDevice != device) {
        if (modeActive && activeDevice != device) revertMonitorLocked();
        DEVMODEW cur{};
        cur.dmSize = sizeof(cur);
        if (!EnumDisplaySettingsExW(device.c_str(), ENUM_CURRENT_SETTINGS, &cur, 0)) return false;
        origMode = cur;
        haveOrigMode = true;
        activeDevice = device;
    }

    saveWindowOnceLocked(w);
    ensureUefLocked();

    const bool sameAsOrig = (int(origMode.dmPelsWidth) == reqW && int(origMode.dmPelsHeight) == reqH &&
                             int(origMode.dmDisplayFrequency) == reqHz);

    if (sameAsOrig) {
        revertMonitorLocked();
    } else {
        startWatchdogLocked(device);
        matched.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
        LONG res = ChangeDisplaySettingsExW(device.c_str(), &matched, nullptr, CDS_FULLSCREEN, nullptr);
        if (res != DISP_CHANGE_SUCCESSFUL) {
            stopWatchdogLocked();
            logger::warn("display: ChangeDisplaySettingsExW {}x{} @ {} Hz failed ({})", reqW, reqH, reqHz, res);
            return false;
        }
        modeActive = true;
        setEmergencyLocked(true, device);
    }

    // Place borderless fullscreen window across the entire target monitor at its updated bounds.
    RECT monRect{};
    if (!findMonitorByDevice(device, monRect)) {
        revertMonitorLocked();
        restoreWindowLocked(w);
        logger::warn("display: target monitor disappeared, restored layout");
        return false;
    }
    if (IsIconic(w) || IsZoomed(w)) ShowWindow(w, SW_RESTORE);
    LONG_PTR st = (savedStyle & ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_MAXIMIZE | WS_MINIMIZE)) | WS_POPUP | WS_VISIBLE;
    LONG_PTR ex = savedExStyle & ~(WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_WINDOWEDGE);
    SetWindowLongPtrW(w, GWL_STYLE, st);
    SetWindowLongPtrW(w, GWL_EXSTYLE, ex);
    int mw = monRect.right - monRect.left;
    int mh = monRect.bottom - monRect.top;
    if (!SetWindowPos(w, HWND_TOP, monRect.left, monRect.top, mw, mh, SWP_FRAMECHANGED | SWP_SHOWWINDOW)) {
        revertMonitorLocked();
        restoreWindowLocked(w);
        logger::warn("display: positioning failed, restored layout");
        return false;
    }
    input::resetClipCache();

    RECT actual{};
    GetClientRect(w, &actual);
    targetW = reqW;
    targetH = reqH;
    targetHz = reqHz;
    targetBpp = reqBpp;
    suspended = false;
    cacheAt = 0;
    logger::info("display: fullscreen {}x{} @ {} Hz applied (client {}x{})", reqW, reqH, reqHz, actual.right, actual.bottom);

    if (askConfirm && !sameAsOrig) {
        confirmed = false;
        confirmW.store(reqW, std::memory_order_relaxed);
        confirmH.store(reqH, std::memory_order_relaxed);
        confirmHz.store(reqHz, std::memory_order_relaxed);
        confirmUntil.store(GetTickCount64() + kConfirmMs, std::memory_order_relaxed);
        confirming.store(true, std::memory_order_release);
        input::freeCursor();
    } else {
        confirmed = true;
        confirming.store(false, std::memory_order_release);
    }
    return true;
}

void applyWindowLayoutLocked(HWND w, const Monitor& mon, bool borderless, int reqW, int reqH) {
    if (!w || !IsWindow(w)) return;
    if (modeActive) revertMonitorLocked();
    confirming.store(false, std::memory_order_release);
    confirmed = false;
    suspended = false;

    saveWindowOnceLocked(w);
    int mw = mon.bounds.right - mon.bounds.left;
    int mh = mon.bounds.bottom - mon.bounds.top;
    int cw = reqW > 0 ? std::min(reqW, mw) : mw;
    int ch = reqH > 0 ? std::min(reqH, mh) : mh;
    int cx = mon.bounds.left + (mw - cw) / 2;
    int cy = mon.bounds.top + (mh - ch) / 2;

    if (IsZoomed(w)) ShowWindow(w, SW_RESTORE);
    LONG_PTR st = savedStyle & ~(WS_MAXIMIZE | WS_MINIMIZE);
    LONG_PTR ex = savedExStyle;
    if (borderless) {
        st &= ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU);
        st |= WS_POPUP;
        ex &= ~(WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_WINDOWEDGE);
    }
    RECT outer{0, 0, cw, ch};
    if (!AdjustWindowRectExForDpi(&outer, DWORD(st), FALSE, DWORD(ex), GetDpiForWindow(w))) return;
    SetWindowLongPtrW(w, GWL_STYLE, st);
    SetWindowLongPtrW(w, GWL_EXSTYLE, ex);
    int width = outer.right - outer.left, height = outer.bottom - outer.top;
    int x = cx + (cw - width) / 2, y = cy + (ch - height) / 2;
    if (!borderless) {
        POINT centre{cx + cw / 2, cy + ch / 2};
        MONITORINFO info{sizeof(MONITORINFO)};
        if (GetMonitorInfoW(MonitorFromPoint(centre, MONITOR_DEFAULTTONEAREST), &info)) {
            const auto& r = info.rcWork;
            width = std::min(width, int(r.right - r.left));
            height = std::min(height, int(r.bottom - r.top));
            x = std::clamp(x, int(r.left), int(r.right) - width);
            y = std::clamp(y, int(r.top), int(r.bottom) - height);
        }
    }
    RECT actual{};
    if (SetWindowPos(w, nullptr, x, y, width, height, SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE) && GetClientRect(w, &actual)) {
        input::resetClipCache();
        logger::info("display: window {}x{}, client {}x{}", cw, ch, actual.right, actual.bottom);
    }
}

void postWindowMsg() {
    HWND w = input::window();
    if (w && IsWindow(w)) PostMessageW(w, kDisplayMsg, 0, 0);
}

} // namespace

static std::vector<Monitor> collect() {
    struct Snapshot {
        std::wstring activeDev;
        bool haveOrig = false;
        DEVMODEW orig{};
    } snap;
    {
        std::scoped_lock g(lock);
        snap.activeDev = activeDevice;
        snap.haveOrig = haveOrigMode && modeActive;
        snap.orig = origMode;
    }

    std::vector<Monitor> out;

    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR hm, HDC, LPRECT, LPARAM lp) -> BOOL {
            auto* list = reinterpret_cast<std::vector<Monitor>*>(lp);
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (!GetMonitorInfoW(hm, &mi)) return TRUE;
            Monitor m;
            m.device = mi.szDevice;
            m.bounds = mi.rcMonitor;
            m.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
            list->push_back(std::move(m));
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&out));

    std::stable_sort(out.begin(), out.end(), [](const Monitor& a, const Monitor& b) { return a.primary && !b.primary; });

    for (auto& m : out) {
        DEVMODEW cur{};
        cur.dmSize = sizeof(cur);
        if (snap.haveOrig && m.device == snap.activeDev) {
            cur = snap.orig;
        } else if (!EnumDisplaySettingsExW(m.device.c_str(), ENUM_CURRENT_SETTINGS, &cur, 0)) {
            continue;
        }
        m.nativeW = int(cur.dmPelsWidth);
        m.nativeH = int(cur.dmPelsHeight);
        m.hz = int(cur.dmDisplayFrequency);
        m.bpp = int(cur.dmBitsPerPel);

        // Strictly enumerate modes matching exact current Hz and bit depth.
        std::vector<std::pair<int, int>> seen;
        for (DWORD i = 0;; i++) {
            DEVMODEW dm{};
            dm.dmSize = sizeof(dm);
            if (!EnumDisplaySettingsExW(m.device.c_str(), i, &dm, 0)) break;
            if (int(dm.dmDisplayFrequency) != m.hz || int(dm.dmBitsPerPel) != m.bpp) continue;
            int w = int(dm.dmPelsWidth), h = int(dm.dmPelsHeight);
            if (w < 640 || h < 480) continue;
            if (std::find(seen.begin(), seen.end(), std::pair{w, h}) != seen.end()) continue;
            seen.push_back({w, h});
            m.modes.push_back({w, h, m.hz, m.bpp, w == m.nativeW && h == m.nativeH});
        }
        std::sort(m.modes.begin(), m.modes.end(), [](const Mode& a, const Mode& b) {
            if (a.native != b.native) return a.native;
            if (a.w != b.w) return a.w > b.w;
            return a.h > b.h;
        });
    }
    return out;
}

void refresh() {
    const auto epoch = displayEpoch.load(std::memory_order_acquire);
    auto mons = collect();
    std::scoped_lock g(shared);
    cachedMons = std::move(mons);
    cachedEpoch = epoch;
    cacheAt = GetTickCount64();
}

std::vector<Monitor> monitors() {
    pageAt = GetTickCount64();
    std::scoped_lock g(shared);
    return cachedMons;
}

void invalidateCache() {
    // WM_DISPLAYCHANGE can run inside ChangeDisplaySettingsExW with lock held.
    displayEpoch.fetch_add(1, std::memory_order_release);
}

int activeMonitorIndex(HWND window, const std::vector<Monitor>& mons) {
    if (!window || !IsWindow(window)) return 0;
    HMONITOR cur = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(cur, &mi)) return 0;
    for (size_t i = 0; i < mons.size(); i++)
        if (mons[i].device == mi.szDevice) return int(i);
    return 0;
}

void request(const Request& req) {
    {
        std::scoped_lock g(shared);
        pending = req;
        hasPending = true;
    }
    postWindowMsg();
}

void setReapplyOnFocus(bool on) { reapplyFocus = on; }

void handleWindowCommand(HWND w) {
    if (!w || !IsWindow(w)) return;
    Request req;
    {
        std::scoped_lock g(shared);
        if (!hasPending) return;
        req = pending;
        hasPending = false;
    }
    WindowChange transition(w);
    if (ui::menuOpen()) ui::toggleMenu(false);

    if (req.restore) {
        std::scoped_lock g(lock);
        lastWindow = w;
        confirming.store(false, std::memory_order_release);
        confirmed = false;
        suspended = false;
        revertMonitorLocked();
        restoreWindowLocked(w);
        publishLocked();
        input::returnCursor();
        return;
    }

    auto mons = collect();
    if (mons.empty()) return;
    int idx = req.monitorIdx < 0 ? activeMonitorIndex(w, mons) : std::clamp(req.monitorIdx, 0, int(mons.size()) - 1);
    const Monitor& mon = mons[size_t(idx)];
    int wTarget = req.w > 0 ? req.w : mon.nativeW;
    int hTarget = req.h > 0 ? req.h : mon.nativeH;

    std::scoped_lock g(lock);
    lastWindow = w;
    reapplyFocus = req.reapplyOnFocus;
    if (req.fullscreen) {
        applyFullscreenLocked(w, mon.device, wTarget, hTarget, mon.hz, mon.bpp, true);
    } else {
        applyWindowLayoutLocked(w, mon, req.borderless, wTarget, hTarget);
    }
    publishLocked();
}

void onActivateApp(HWND w, bool active) {
    if (changingWindow) {
        deferredFocus = active ? 1 : 0;
        return;
    }
    WindowChange transition(w);
    std::scoped_lock g(lock);
    lastWindow = w;
    if (!active) {
        if (confirming.load(std::memory_order_acquire)) {
            // Alt+Tab during 10-second confirmation immediately cancels and restores original resolution.
            confirming.store(false, std::memory_order_release);
            confirmed = false;
            suspended = false;
            revertMonitorLocked();
            restoreWindowLocked(w);
            publishLocked();
            logger::info("display: reverted unconfirmed resolution on focus loss");
            return;
        }
        if (modeActive && !suspended) {
            revertMonitorLocked();
            suspended = true;
            if (w && IsWindow(w) && !IsIconic(w)) ShowWindow(w, SW_MINIMIZE);
            input::resetClipCache();
            publishLocked();
            logger::info("display: suspended fullscreen resolution on Alt+Tab");
        }
    } else if (suspended && confirmed && reapplyFocus && !activeDevice.empty() && targetW > 0 && targetH > 0) {
        if (!applyFullscreenLocked(w, activeDevice, targetW, targetH, targetHz, targetBpp, false)) {
            suspended = false;
            confirmed = false;
            restoreWindowLocked(w);
        }
        publishLocked();
    }
}

void onDestroy(HWND w) {
    std::scoped_lock g(lock);
    confirming.store(false, std::memory_order_release);
    confirmed = false;
    suspended = false;
    revertMonitorLocked();
    if (w && IsWindow(w)) windowSaved = false;
    publishLocked();
}

bool confirmPending() { return confirming.load(std::memory_order_acquire); }

void cancelConfirm() {
    if (!confirming.exchange(false, std::memory_order_acq_rel)) return;
    Request r{};
    r.restore = true;
    request(r);
}

void tick() {
    const ULONGLONG asked = pageAt.load();
    if (asked && GetTickCount64() - asked < 500) {
        const ULONGLONG at = cacheAt.load();
        if (!at || GetTickCount64() - at >= kCacheTtlMs || cachedEpoch != displayEpoch) refresh();
    }
    if (!confirming.load(std::memory_order_acquire)) return;
    ULONGLONG now = GetTickCount64();
    ULONGLONG until = confirmUntil.load(std::memory_order_relaxed);
    if (now >= until) {
        logger::info("display: 10s confirmation timed out, reverting resolution");
        cancelConfirm();
    }
}

void drawConfirmOverlay() {
    if (!confirming.load(std::memory_order_acquire)) return;
    ULONGLONG now = GetTickCount64();
    ULONGLONG until = confirmUntil.load(std::memory_order_relaxed);
    float remSec = until > now ? float(until - now) * 0.001f : 0.f;
    float frac = std::clamp(remSec / (float(kConfirmMs) * 0.001f), 0.f, 1.f);
    if (remSec <= 0.f) {
        cancelConfirm();
        return;
    }

    float sc = ui::scale();
    ImVec2 view = ImGui::GetIO().DisplaySize;
    float w = std::round(360.f * sc);
    float h = std::round(156.f * sc);
    ImVec2 pos{std::round((view.x - w) * 0.5f), std::round((view.y - h) * 0.5f)};

    ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize({w, h}, ImGuiCond_Always);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.f, 0.f});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 0));
    if (ImGui::Begin("##facet_disp_confirm", nullptr, flags)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 a = ImGui::GetWindowPos();
        ImVec2 b{a.x + w, a.y + h};
        float headH = std::round(36.f * sc);
        theme::card(dl, a, b, headH, frac);
        theme::write(dl, theme::bold(), 15.f * sc, {a.x + 14.f * sc, a.y + (headH - 15.f * sc) * 0.5f},
                     theme::text(1.f), i18n::tr("Keep this resolution?"));

        char resBuf[64]{};
        std::snprintf(resBuf, sizeof(resBuf), "%d \xC3\x97 %d  @  %d Hz",
                      confirmW.load(std::memory_order_relaxed), confirmH.load(std::memory_order_relaxed),
                      confirmHz.load(std::memory_order_relaxed));
        theme::write(dl, theme::mono(), 15.f * sc, {a.x + 14.f * sc, a.y + headH + 14.f * sc},
                     theme::accent2(1.f), resBuf);

        char secBuf[96]{};
        std::snprintf(secBuf, sizeof(secBuf), i18n::tr("Reverting automatically in %d s …"), int(std::ceil(remSec)));
        theme::write(dl, theme::regular(), 13.f * sc, {a.x + 14.f * sc, a.y + headH + 40.f * sc},
                     theme::muted(1.f), secBuf);

        ImGui::SetCursorScreenPos({a.x + 14.f * sc, b.y - 44.f * sc});
        if (theme::button("Keep")) {
            confirmed = true;
            confirming.store(false, std::memory_order_release);
            input::resetClipCache();
            input::returnCursor();
            logger::info("display: resolution confirmed by user");
        }
        ImGui::SameLine(0.f, 10.f * sc);
        if (theme::button("Revert now")) {
            logger::info("display: user reverted resolution");
            cancelConfirm();
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

void shutdown() {
    std::scoped_lock g(lock);
    confirming.store(false, std::memory_order_release);
    confirmed = false;
    suspended = false;
    revertMonitorLocked();
    restoreWindowLocked(lastWindow ? lastWindow : input::window());
    removeUefLocked();
}

void emergencyRestore() {
    if (!emergencyActive.exchange(false, std::memory_order_acq_rel)) return;
    const wchar_t* dev = emergencyDevice[0] ? emergencyDevice : nullptr;
    ChangeDisplaySettingsExW(dev, nullptr, nullptr, 0, nullptr);
}

Status status() {
    std::scoped_lock g(shared);
    Status s = published;
    s.confirming = confirming.load(std::memory_order_relaxed);
    s.watchdogRunning = watchRunning.load(std::memory_order_relaxed);
    return s;
}

} // namespace display

static const i18n::Entry displayGerman[] = {
    {"Keep this resolution?", "Diese Auflösung behalten?"},
    {"Reverting automatically in %d s …", "Automatisch zurück in %d s …"},
    {"Keep", "Behalten"},
    {"Revert now", "Sofort zurück"},
};
static const i18n::Table displayGermanTable(displayGerman);
