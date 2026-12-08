#include "Ui.hpp"
#include "Hud.hpp"
#include "Theme.hpp"
#include "core/Client.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "hook/Input.hpp"
#include "modules/Module.hpp"

#include <d3d11.h>
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <mutex>
#include <utility>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace ui {

namespace {

struct Message {
    UINT msg;
    WPARAM wp;
    LPARAM lp;
};

// raw mouse input that never arrived as a window message
constexpr UINT rawButton = WM_APP + 0x4601;
constexpr UINT rawWheel = WM_APP + 0x4602;

HWND hwnd = nullptr;
bool ready = false;
bool bound = false;
std::atomic<bool> open{false};
float shown = 0.f;
bool drew = false;
float currentScale = 1.f;
float styledScale = 0.f;
LARGE_INTEGER qpf{}, last{};
float frameDt = 0.f;

constexpr float welcomeIn = 0.4f, welcomeHold = 5.f, welcomeOut = 0.45f;
bool welcoming = true;
float welcomeAt = 0.f;

std::mutex inboxLock;
std::vector<Message> inbox;
std::atomic<ULONGLONG> legacyMouseAt{0};

void push(UINT msg, WPARAM wp, LPARAM lp) {
    std::scoped_lock g(inboxLock);
    if (inbox.size() < 512) inbox.push_back({msg, wp, lp});
}

void drain() {
    std::vector<Message> batch;
    {
        std::scoped_lock g(inboxLock);
        batch.swap(inbox);
    }
    auto& io = ImGui::GetIO();
    for (auto& m : batch) {
        if (m.msg == rawButton) io.AddMouseButtonEvent(int(m.wp), m.lp != 0);
        else if (m.msg == rawWheel) io.AddMouseWheelEvent(0.f, float(intptr_t(m.wp)) / 120.f);
        else ImGui_ImplWin32_WndProcHandler(hwnd, m.msg, m.wp, m.lp);
    }
}

// legacy mouse messages carry the same clicks; raw ones only count while the game has turned those off
bool legacyMouse() { return GetTickCount64() - legacyMouseAt.load() < 2000; }

float ease(float t) { return 1.f - (1.f - t) * (1.f - t) * (1.f - t); }

void updateScale() {
    RECT r{};
    if (GetClientRect(hwnd, &r) && r.bottom > 0) currentScale = std::clamp(float(r.bottom) / 1080.f, 0.8f, 2.4f);
    if (currentScale != styledScale) {
        theme::load(currentScale);
        styledScale = currentScale;
    }
}

void animate() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    float dt = std::min(float(double(now.QuadPart - last.QuadPart) / double(qpf.QuadPart)), 0.1f);
    last = now;
    frameDt = dt;
    if (open) shown = std::min(1.f, shown + dt / 0.16f);
    else shown = std::max(0.f, shown - dt / 0.11f);
}

// opening the menu sends the card away early
void welcome() {
    welcomeAt += frameDt;
    if (open) welcomeAt = std::max(welcomeAt, welcomeIn + welcomeHold);
    float leave = std::clamp((welcomeAt - welcomeIn - welcomeHold) / welcomeOut, 0.f, 1.f);
    float alpha = ease(std::min(1.f, welcomeAt / welcomeIn)) * (1.f - leave * leave);
    theme::welcome(alpha, 1.f - std::clamp((welcomeAt - welcomeIn) / welcomeHold, 0.f, 1.f));
    welcoming = leave < 1.f;
}

void trackMouse() {
    auto& io = ImGui::GetIO();
    if (!open) {
        io.MouseDrawCursor = false;
        return;
    }
    POINT p;
    if (!legacyMouse() && GetCursorPos(&p) && ScreenToClient(hwnd, &p)) io.AddMousePosEvent(float(p.x), float(p.y));
    // in game the cursor is hidden, so the menu draws its own; on the game's menus Windows already shows one
    CURSORINFO ci{sizeof(ci)};
    io.MouseDrawCursor = GetCursorInfo(&ci) && !(ci.flags & CURSOR_SHOWING);
}

}

bool init(HWND window, ID3D11Device* device, ID3D11DeviceContext* context) {
    if (ready) return bound || (bound = ImGui_ImplDX11_Init(device, context));
    hwnd = window;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    if (!ImGui_ImplWin32_Init(window) || !ImGui_ImplDX11_Init(device, context)) {
        logger::error("imgui setup failed");
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    QueryPerformanceFrequency(&qpf);
    QueryPerformanceCounter(&last);
    updateScale();
    if (!input::install(window)) logger::warn("menu key unavailable, the window could not be hooked");
    ready = true;
    bound = true;
    logger::info("menu ready");
    return true;
}

void frame() {
    if (!ready || !bound) return;
    input::Ours ours;
    animate();
    updateScale();
    drain();
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    trackMouse();
    ImGui::NewFrame();
    // an exception out of a module would leave windows and the font pushed; EndFrame unwinds ImGui's stacks so the
    // next NewFrame starts clean
    try {
        ImGui::PushFont(theme::regular(), 15.f * currentScale);
        // the editor shows samples of every pill, so the live ones stay out of the way meanwhile
        bool editing = open && hud::editing();
        if (!editing) modules::frame(ImGui::GetBackgroundDrawList());
        if (welcoming) welcome();
        hud::frame();
        if (shown > 0.f && !editing) theme::menu(ease(shown));
        if (client::unloadWaiting()) theme::notice(i18n::tr("Press Esc and Facet unloads without turning your view"));
        ImGui::PopFont();
    } catch (...) {
        ImGui::EndFrame();
        throw;
    }
    ImGui::Render();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    drew = true;
}

// the device went away; the window side and the menu state stay, init() binds the next device
void unbind() {
    if (!bound) return;
    bound = false;
    ImGui_ImplDX11_Shutdown();
}

void shutdown() {
    if (!ready) return;
    ready = false;
    unbind();
    theme::unload();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
}

bool wantsFrame() {
    bool want = ready && bound && (open || shown > 0.f || welcoming || modules::anyDraws() || client::unloadWaiting());
    if (!want) {
        drew = false;
        QueryPerformanceCounter(&last);
    }
    return want;
}

bool drewLastFrame() { return drew; }
bool menuOpen() { return open; }
bool capturing() { return open; }

void toggleMenu(bool on) {
    if (open == on) return;
    if (on && !ready) {
        // opening without a frame would only lock the game's input behind an invisible menu
        static bool told = false;
        if (!std::exchange(told, true)) logger::warn("menu key pressed, but the overlay has not drawn a frame yet");
        return;
    }
    if (on) {
        open = true;
        static bool told = false;
        if (!std::exchange(told, true)) logger::info("menu opened");
        input::freeCursor();
        return;
    }
    input::captureKey(nullptr);
    input::returnCursor();
    hud::edit(false);
    open = false;
}

bool wndProc(HWND, UINT msg, WPARAM wp, LPARAM lp) {
    if (!ready) return false;
    bool mouse = msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST;
    bool key = (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) || msg == WM_CHAR;
    if (msg == WM_KILLFOCUS || msg == WM_SETFOCUS) {
        push(msg, wp, lp);
        return false;
    }
    if (!open) return false;
    if (mouse) legacyMouseAt = GetTickCount64();
    if (mouse || key) push(msg, wp, lp);
    return mouse || key || msg == WM_INPUT;
}

void mouseButton(int button, bool down) {
    if (open && !legacyMouse()) push(rawButton, WPARAM(button), down);
}

void mouseWheel(float notches) {
    if (open && !legacyMouse()) push(rawWheel, WPARAM(intptr_t(notches * 120.f)), 0);
}

float scale() { return currentScale; }

}

static const i18n::Entry german[] = {
    {"Press Esc and Facet unloads without turning your view", "Drück Esc, dann entlädt sich Facet, ohne dass sich deine Sicht dreht"},
};
static const i18n::Table table(german);
