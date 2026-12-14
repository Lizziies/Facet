#include "Image.hpp"
#include "Lang.hpp"
#include "Log.hpp"
#include "Payload.hpp"
#include "Update.hpp"
#include "View.hpp"
#include "Worker.hpp"
#include "core/Prefs.hpp"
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
    releaseTarget();
    if (swap) swap->Release();
    if (context) context->Release();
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
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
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
    std::ifstream in(settingsFile());
    std::string line;
    while (std::getline(in, line)) {
        if (line.starts_with("auto=")) s.autoInject = line[5] == '1';
        if (line.starts_with("close=")) s.closeAfter = line[6] == '1';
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
        out << "auto=" << s.autoInject << "\nclose=" << s.closeAfter << "\n";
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

void applyScale(HWND window) {
    UINT dpi = GetDpiForWindow(window);
    scale = dpi ? float(dpi) / 96.f : 1.f;
    view::setScale(scale);
}

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui_ImplWin32_WndProcHandler(w, msg, wp, lp)) return 1;
    switch (msg) {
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
        if (swap && wp != SIZE_MINIMIZED) {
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
};

StartArgs parseArgs() {
    StartArgs args;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return args;
    for (int i = 1; i < argc; i++) {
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

HWND createWindow(HINSTANCE inst) {
    HICON icon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
    WNDCLASSEXW wc{sizeof(wc), CS_CLASSDC, proc, 0, 0, inst, icon, LoadCursorW(nullptr, IDC_ARROW), CreateSolidBrush(RGB(0x14, 0x12, 0x15)), nullptr, className, icon};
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
    view::Settings saved = settings;
    worker::setAuto(settings.autoInject);
    prefs::init(root, loaderlog::info, loaderlog::warn);
    worker::start(dll, root);
    // the switches follow video.ini when Facet's menu in the game changes it
    std::optional<video::Choice> videoSeen = chosen;
    ULONGLONG videoReadAt = 0;
#ifndef FACET_PLAYTEST
    // a test build carries a suffix, so every release of its version looks newer and would replace it
    if (std::string_view(FACET_VERSION).find('-') == std::string_view::npos) update::start(exe, window);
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
        // while the player is in the game the window needs no full frame rate; occluded means Present returned at once
        if (presented == DXGI_STATUS_OCCLUDED) Sleep(100);
        else if (GetForegroundWindow() != window) Sleep(30);
        if (std::tie(settings.autoInject, settings.closeAfter) != std::tie(saved.autoInject, saved.closeAfter)) writeSettings(settings);
        if (std::tie(settings.vsync, settings.inputResponse) != std::tie(saved.vsync, saved.inputResponse)) {
            chooseVideo(root, settings);
            videoSeen = video::Choice{settings.vsync, settings.inputResponse};
        } else if (GetTickCount64() >= videoReadAt) {
            videoReadAt = GetTickCount64() + 1000;
            auto disk = root.empty() ? std::nullopt : video::load(root);
            if (disk && disk != videoSeen) {
                videoSeen = disk;
                settings.vsync = disk->vsync;
                settings.inputResponse = disk->inputResponse;
            }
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
    worker::stop();
    if (single) CloseHandle(single);
    loaderlog::close();
    CoUninitialize();
    return 0;
}
