#include "Channel.hpp"
#include "Image.hpp"
#include "Lang.hpp"
#include "Log.hpp"
#include "Payload.hpp"
#include "Update.hpp"
#include "Usage.hpp"
#include "Versions.hpp"
#include "View.hpp"
#include "Worker.hpp"
#include "core/MainClient.hpp"
#include "core/Prefs.hpp"
#include "core/Scheme.hpp"
#include "core/Video.hpp"

#include <windows.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>

#ifndef FACET_VERSION
#define FACET_VERSION "dev"
#endif

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace fs = std::filesystem;

namespace {

constexpr wchar_t className[] = L"FacetLoader";

ID3D11Device* device = nullptr;
ID3D11DeviceContext* context = nullptr;
IDXGISwapChain* swap = nullptr;
ID3D11RenderTargetView* target = nullptr;
float scale = 1.f;
bool deviceLost = false;

void createTarget() {
    ID3D11Texture2D* back = nullptr;
    if (FAILED(swap->GetBuffer(0, IID_PPV_ARGS(&back)))) return;
    device->CreateRenderTargetView(back, nullptr, &target);
    back->Release();
}

void releaseTarget() {
    if (target) target->Release();
    target = nullptr;
}

void releaseDevice() {
    if (context) context->OMSetRenderTargets(0, nullptr, nullptr);
    releaseTarget();
    if (swap) swap->Release();
    if (context) {
        context->Flush();
        context->Release();
    }
    if (device) device->Release();
    swap = nullptr;
    context = nullptr;
    device = nullptr;
}

bool createDevice(HWND window) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = window;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    for (auto driver : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
        if (SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, driver, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &swap, &device, nullptr, &context))) {
            createTarget();
            return true;
        }
    return false;
}

fs::path settingsFile() {
    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) return {};
    fs::path dir = fs::path(local) / L"Facet";
    CoTaskMemFree(local);
    return dir / L"loader.ini";
}

view::Settings readSettings() {
    view::Settings s;
    s.beta = true;
    std::ifstream in(settingsFile());
    std::string line;
    while (std::getline(in, line)) {
        if (line.starts_with("auto=")) s.autoInject = line[5] == '1';
        if (line.starts_with("close=")) s.closeAfter = line[6] == '1';
        if (line.starts_with("beta=")) s.beta = line[5] == '1';
        if (line.starts_with("nobeta=")) s.betaDeclined = line.substr(7);
        if (line.starts_with("count=")) s.count = line[6] == '1';
    }
    return s;
}

void writeSettings(const view::Settings& s) {
    auto file = settingsFile();
    if (file.empty()) return;
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    auto temp = file;
    temp += L".tmp";
    {
        std::ofstream out(temp);
        out << "auto=" << s.autoInject << "\nclose=" << s.closeAfter << "\nbeta=" << s.beta << "\ncount=" << s.count << "\n";
        if (!s.betaDeclined.empty()) out << "nobeta=" << s.betaDeclined << "\n";
        if (!out) return;
    }
    MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
}

// before the player chose, the switches show what the game does, and it ignores improved input response without its VSync
video::Choice gameVideo() {
    video::Choice c = video::fromGame().value_or(video::Choice{});
    if (!c.vsync) c.inputResponse = false;
    return c;
}

void chooseVideo(const fs::path& root, const view::Settings& s) {
    video::Choice c{s.vsync, s.inputResponse};
    if (root.empty() || !video::save(root, c)) {
        loaderlog::warn("video: video.ini could not be written");
        return;
    }
    worker::videoChanged();
}

std::string describe(mainclient::Choice c) {
    if (c.main == mainclient::Kind::none) return "main client: none, facet sets camera and input";
    return std::format("main client: {}, camera and input from {}", mainclient::key(c.main), c.own ? "facet" : mainclient::key(c.main));
}

void chooseClient(const fs::path& root, mainclient::Choice c) {
    if (root.empty() || !mainclient::save(root, c)) loaderlog::warn("main client: client.ini could not be written");
    worker::setMain(c);
    loaderlog::info(describe(c));
}

void chooseScheme(const fs::path& root, scheme::Choice c) {
    if (root.empty() || !scheme::save(root, c)) loaderlog::warn("look: look.ini could not be written");
}

void applyScale(HWND window) {
    UINT dpi = GetDpiForWindow(window);
    scale = dpi ? float(dpi) / 96.f : 1.f;
    view::setScale(scale);
}

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui_ImplWin32_WndProcHandler(w, msg, wp, lp)) return 1;
    switch (msg) {
    case WM_ERASEBKGND:
        // Direct3D owns the entire client area, including exposed strips during a move.
        return 1;
    case WM_NCCALCSIZE:
        // the client area covers the whole window; DWM still draws the shadow and the rounded corners
        if (wp) return 0;
        break;
    case WM_NCHITTEST: {
        POINT p{LOWORD(lp), HIWORD(lp)};
        p.x = short(p.x), p.y = short(p.y);
        ScreenToClient(w, &p);
        RECT r;
        GetClientRect(w, &r);
        if (p.y >= 0 && p.y < LONG(view::titleHeight()) && p.x < r.right - LONG(view::closeZone()) &&
            !view::hitsControl(float(p.x), float(p.y)))
            return HTCAPTION;
        return HTCLIENT;
    }
    case WM_SIZE:
        if (swap && wp != SIZE_MINIMIZED && LOWORD(lp) && HIWORD(lp)) {
            context->OMSetRenderTargets(0, nullptr, nullptr);
            releaseTarget();
            if (SUCCEEDED(swap->ResizeBuffers(0, LOWORD(lp), HIWORD(lp), DXGI_FORMAT_UNKNOWN, 0))) createTarget();
            if (!target) deviceLost = true;
        }
        return 0;
    case WM_DPICHANGED: {
        applyScale(w);
        auto* r = reinterpret_cast<RECT*>(lp);
        SetWindowPos(w, nullptr, r->left, r->top, int(view::baseWidth() * scale), int(view::baseHeight() * scale), SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SYSCOMMAND:
        if ((wp & 0xfff0) == SC_KEYMENU) return 0;
        break;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

fs::path exePath() {
    wchar_t self[MAX_PATH * 4]{};
    GetModuleFileNameW(nullptr, self, DWORD(std::size(self)));
    return fs::path(self);
}

struct StartArgs {
    DWORD waitPid = 0;
    std::string expectedVersion;
    bool watchDisplay = false;
    DWORD watchPid = 0;
    std::wstring watchDevice;
    std::wstring watchEvent;
};

StartArgs parseArgs() {
    StartArgs args;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return args;
    for (int i = 1; i < argc; i++) {
        if (wcscmp(argv[i], L"--watch-display") == 0 && i + 3 < argc) {
            args.watchDisplay = true;
            args.watchPid = wcstoul(argv[i + 1], nullptr, 10);
            args.watchDevice = argv[i + 2];
            args.watchEvent = argv[i + 3];
            break;
        }
        if (wcscmp(argv[i], L"--updated") == 0 && i + 1 < argc) {
            args.waitPid = wcstoul(argv[i + 1], nullptr, 10);
            if (i + 2 < argc) {
                int n = WideCharToMultiByte(CP_UTF8, 0, argv[i + 2], -1, nullptr, 0, nullptr, nullptr);
                if (n > 1) {
                    args.expectedVersion.assign(size_t(n - 1), '\0');
                    WideCharToMultiByte(CP_UTF8, 0, argv[i + 2], -1, args.expectedVersion.data(), n, nullptr, nullptr);
                }
            }
            break;
        }
    }
    LocalFree(argv);
    return args;
}

int runDisplayWatchdog(DWORD pid, const std::wstring& device, const std::wstring& eventName) {
    if (!pid) return 0;
    HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
    HANDLE stopEvt = eventName.empty() ? nullptr : OpenEventW(SYNCHRONIZE, FALSE, eventName.c_str());
    bool diedUnexpectedly = false;
    auto marker = settingsFile().parent_path() / L"display.active";
    if (!eventName.empty() && !stopEvt) {
        // Creator already closed the stop event before we attached:
        // only restore if the marker is still present AND the process is no longer alive.
        std::error_code ec;
        bool alive = proc && WaitForSingleObject(proc, 0) == WAIT_TIMEOUT;
        diedUnexpectedly = !alive && std::filesystem::exists(marker, ec);
        if (proc) CloseHandle(proc);
    } else if (proc) {
        if (stopEvt) {
            HANDLE handles[2] = {stopEvt, proc};
            DWORD w = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
            diedUnexpectedly = (w == WAIT_OBJECT_0 + 1);
        } else {
            WaitForSingleObject(proc, INFINITE);
            diedUnexpectedly = true;
        }
        CloseHandle(proc);
    } else {
        // Process already exited before watchdog attached: check if marker still exists.
        std::error_code ec;
        diedUnexpectedly = std::filesystem::exists(marker, ec);
    }
    if (stopEvt) CloseHandle(stopEvt);

    if (diedUnexpectedly) {
        const wchar_t* dev = device.empty() ? nullptr : device.c_str();
        ChangeDisplaySettingsExW(dev, nullptr, nullptr, 0, nullptr);
        std::error_code ec;
        std::filesystem::remove(marker, ec);
    }
    return 0;
}

void writeLoaderPath(const fs::path& exe) {
    auto dir = settingsFile().parent_path();
    if (dir.empty()) return;
    std::error_code ec;
    fs::create_directories(dir, ec);
    // Clean up any stale display mode left by a previously killed Minecraft process.
    auto marker = dir / L"display.active";
    if (fs::exists(marker, ec)) {
        std::ifstream in(marker, std::ios::binary);
        DWORD pid = 0;
        std::string devUtf8;
        if (in >> pid) {
            std::getline(in, devUtf8);
            std::getline(in, devUtf8);
            while (!devUtf8.empty() && (devUtf8.back() == '\r' || devUtf8.back() == '\n')) devUtf8.pop_back();
            HANDLE h = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
            bool alive = h && WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
            if (h) CloseHandle(h);
            if (!alive) {
                std::wstring devW;
                if (!devUtf8.empty()) {
                    int n = MultiByteToWideChar(CP_UTF8, 0, devUtf8.c_str(), -1, nullptr, 0);
                    if (n > 1) {
                        devW.assign(size_t(n - 1), L'\0');
                        MultiByteToWideChar(CP_UTF8, 0, devUtf8.c_str(), -1, devW.data(), n);
                    }
                }
                ChangeDisplaySettingsExW(devW.empty() ? nullptr : devW.c_str(), nullptr, nullptr, 0, nullptr);
                fs::remove(marker, ec);
            }
        }
    }
    auto file = dir / L"loader.path";
    std::wstring w = exe.wstring();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return;
    std::string utf8(size_t(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, utf8.data(), n, nullptr, nullptr);
    auto tmp = file;
    tmp += L".tmp";
    {
        std::ofstream out(tmp, std::ios::out | std::ios::trunc | std::ios::binary);
        out << utf8 << "\n";
        if (!out) return;
    }
    MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
}

HWND createWindow(HINSTANCE inst) {
    HICON icon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
    WNDCLASSEXW wc{sizeof(wc), 0, proc, 0, 0, inst, icon, LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr, className, icon};
    RegisterClassExW(&wc);

    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(monitor, &mi);
    UINT dpiX = 96, dpiY = 96;
    using GetDpi = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    if (auto shcore = LoadLibraryW(L"shcore.dll"))
        if (auto get = reinterpret_cast<GetDpi>(reinterpret_cast<void*>(GetProcAddress(shcore, "GetDpiForMonitor")))) get(monitor, 0, &dpiX, &dpiY);
    float s = float(dpiX) / 96.f;
    int w = int(view::baseWidth() * s), h = int(view::baseHeight() * s);
    RECT work = mi.rcWork;
    int x = work.left + (work.right - work.left - w) / 2, y = work.top + (work.bottom - work.top - h) / 2;

    HWND window = CreateWindowExW(0, className, L"Facet", WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, x, y, w, h, nullptr, nullptr, inst, nullptr);
    MARGINS margins{1, 1, 1, 1};
    DwmExtendFrameIntoClientArea(window, &margins);
    // DWMWA_WINDOW_CORNER_PREFERENCE = DWMWCP_ROUND, Windows 11 only; older versions ignore it
    DWORD round = 2;
    DwmSetWindowAttribute(window, 33, &round, sizeof(round));
    SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    return window;
}

void styleImGui() {
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    ImGui::StyleColorsDark();
}

}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    fs::path exe = exePath();
    StartArgs startArgs = parseArgs();
    if (startArgs.watchDisplay) {
        CoUninitialize();
        return runDisplayWatchdog(startArgs.watchPid, startArgs.watchDevice, startArgs.watchEvent);
    }
    writeLoaderPath(exe);
    update::waitForProcess(startArgs.waitPid);

    HANDLE single = nullptr;
    for (int attempt = 0; attempt < 25; attempt++) {
        single = CreateMutexW(nullptr, TRUE, L"Local\\FacetLoader");
        if (GetLastError() != ERROR_ALREADY_EXISTS) break;
        if (single) {
            CloseHandle(single);
            single = nullptr;
        }
        if (startArgs.waitPid == 0) break;
        Sleep(200);
    }
    if (!single) {
        if (HWND other = FindWindowW(className, nullptr)) {
            ShowWindow(other, SW_RESTORE);
            SetForegroundWindow(other);
        }
        CoUninitialize();
        return 0;
    }

    loaderlog::open();
    loaderlog::info(std::format("loader started (version {})", FACET_VERSION));
    // a dev build without the embedded dll falls back to one next to the exe
    fs::path dll = payload::unpack();
    if (dll.empty()) dll = exe.parent_path() / L"Facet.dll";
#ifndef FACET_PLAYTEST
    else payload::prune(dll);
    update::cleanupAfterStart(exe, dll, startArgs.expectedVersion);
#endif

    lang::load();
    std::error_code ec;
    if (!fs::exists(dll, ec)) {
        loaderlog::error("Facet.dll is not available");
        MessageBoxW(nullptr, lang::wide("Facet.dll could not be unpacked. Your antivirus may have blocked it.").c_str(), L"Facet", MB_ICONERROR);
        CloseHandle(single);
        loaderlog::close();
        CoUninitialize();
        return 1;
    }

    HWND window = createWindow(inst);
    if (!createDevice(window)) {
        loaderlog::error("DirectX 11 could not be started");
        MessageBoxW(nullptr, lang::wide("DirectX 11 could not be started.").c_str(), L"Facet", MB_ICONERROR);
        DestroyWindow(window);
        if (single) CloseHandle(single);
        loaderlog::close();
        return 1;
    }
    applyScale(window);

    ImGui::CreateContext();
    styleImGui();
    ImGui_ImplWin32_Init(window);
    ImGui_ImplDX11_Init(device, context);
    view::loadFonts();
    Picture hero = loadPicture(device, {}, 5);
    view::setPicture(hero.view, hero.width, hero.height);
    bool renderer = true;
    // a driver update or TDR removes the device; everything on it is rebuilt, the font atlas re-uploads itself
    auto rebuild = [&] {
        if (renderer) ImGui_ImplDX11_Shutdown();
        renderer = false;
        if (hero.view) hero.view->Release();
        hero = {};
        view::setPicture(nullptr, 0, 0);
        releaseDevice();
        if (!createDevice(window)) return;
        ImGui_ImplDX11_Init(device, context);
        renderer = true;
        hero = loadPicture(device, {}, 5);
        view::setPicture(hero.view, hero.width, hero.height);
        deviceLost = false;
    };

    fs::path root = settingsFile().parent_path();
    std::optional<video::Choice> chosen = root.empty() ? std::nullopt : video::load(root);
    video::Choice videoNow = chosen ? *chosen : gameVideo();
    view::Settings settings = readSettings();
    settings.vsync = videoNow.vsync;
    settings.inputResponse = videoNow.inputResponse;
    if (auto look = root.empty() ? std::nullopt : scheme::load(root)) settings.look = *look;
    // a first start picks the client installed here; the choice is saved at once, because the dll reads it too
    std::optional<mainclient::Choice> client = root.empty() ? std::nullopt : mainclient::load(root);
    settings.client = client.value_or(mainclient::guess());
    if (client) {
        worker::setMain(settings.client);
        loaderlog::info(describe(settings.client));
    } else {
        chooseClient(root, settings.client);
    }
    view::Settings saved = settings;
    worker::setAuto(settings.autoInject);
    prefs::init(root, loaderlog::info, loaderlog::warn);
    worker::start(dll, root);
    usage::start(root, settings.count);
    if (!root.empty()) versions::start(root);
    // the switches follow video.ini and the accent follows look.ini when Facet's menu in the game changes them
    std::optional<video::Choice> videoSeen = chosen;
    ULONGLONG readAt = 0;
#ifndef FACET_PLAYTEST
    // a test build carries a suffix, so every release of its version looks newer and would replace it; a beta updates
    if (channel::updates(FACET_VERSION)) update::start(exe, window, settings.beta, settings.betaDeclined);
#endif

    ShowWindow(window, show);
    UpdateWindow(window);

    bool running = true;
    while (running) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) running = false;
        }
        if (!running || update::restartRequested()) break;
        if (deviceLost || !target) {
            rebuild();
            if (deviceLost || !target) {
                Sleep(500);
                continue;
            }
        }
        if (IsIconic(window)) {
            view::tick(settings);
            if (view::closeDue() || update::restartRequested()) break;
            Sleep(100);
            continue;
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        if (!view::frame(window, settings) || update::restartRequested()) running = false;
        ImGui::Render();
        const float clear[4] = {0.078f, 0.071f, 0.082f, 1.f};
        context->OMSetRenderTargets(1, &target, nullptr);
        context->ClearRenderTargetView(target, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        HRESULT presented = swap->Present(1, 0);
        if (presented == DXGI_ERROR_DEVICE_REMOVED || presented == DXGI_ERROR_DEVICE_RESET) deviceLost = true;
        // While the player is in the game the loader shows a new frame once a second and gives the GPU and the
        // compositor nothing else to do next to it; any input to the loader wakes it at once. Occluded means Present
        // returned at once.
        if (worker::gameInFront()) MsgWaitForMultipleObjects(0, nullptr, FALSE, 1000, QS_ALLINPUT);
        else if (presented == DXGI_STATUS_OCCLUDED) Sleep(100);
        else if (GetForegroundWindow() != window) Sleep(30);
        if (std::tie(settings.autoInject, settings.closeAfter, settings.beta, settings.betaDeclined, settings.count) !=
            std::tie(saved.autoInject, saved.closeAfter, saved.beta, saved.betaDeclined, saved.count))
            writeSettings(settings);
        if (settings.count != saved.count) usage::setOn(settings.count);
        if (std::tie(settings.beta, settings.betaDeclined) != std::tie(saved.beta, saved.betaDeclined))
            update::setBeta(settings.beta, settings.betaDeclined);
        if (settings.client != saved.client) chooseClient(root, settings.client);
        if (settings.look != saved.look) chooseScheme(root, settings.look);
        if (std::tie(settings.vsync, settings.inputResponse) != std::tie(saved.vsync, saved.inputResponse)) {
            chooseVideo(root, settings);
            videoSeen = video::Choice{settings.vsync, settings.inputResponse};
        } else if (GetTickCount64() >= readAt) {
            readAt = GetTickCount64() + 1000;
            auto disk = root.empty() ? std::nullopt : video::load(root);
            if (disk && disk != videoSeen) {
                videoSeen = disk;
                settings.vsync = disk->vsync;
                settings.inputResponse = disk->inputResponse;
            }
            if (auto look = root.empty() ? std::nullopt : scheme::load(root)) settings.look = *look;
        }
        saved = settings;
    }

    // tear down the window before joining background threads so another launch cannot restore a dying window
    ShowWindow(window, SW_HIDE);
    update::detachWindow();
    if (renderer) ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    if (hero.view) hero.view->Release();
    releaseDevice();
    DestroyWindow(window);
    update::stop();
    usage::stop();
    worker::stop();
    versions::stop();
    if (single) CloseHandle(single);
    loaderlog::close();
    CoUninitialize();
    return 0;
}
