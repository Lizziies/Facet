#include "Ui.hpp"
#include "About.hpp"
#include "Bind.hpp"
#include "Frost.hpp"
#include "Hud.hpp"
#include "Theme.hpp"
#include "Toast.hpp"
#include "core/Client.hpp"
#include "core/Clipboard.hpp"
#include "core/Config.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "hook/Display.hpp"
#include "hook/Input.hpp"
#include "modules/Module.hpp"

#include <d3d11.h>
#include <imgui.h>
#include <imgui_internal.h>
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
ID3D11Device* currentDevice = nullptr;
std::atomic<bool> ready{false};
std::atomic<bool> bound{false};
std::atomic<bool> open{false};
std::atomic<bool> closing{false};
std::atomic<bool> textInput{false};
std::atomic<bool> closeReset{false};
std::atomic<unsigned> opened{0};
std::atomic<bool> skipCloseFade{false};
float shown = 0.f;
std::atomic<int> vertices{0};
float currentScale = 1.f;
float styledScale = 0.f;
LARGE_INTEGER qpf{}, last{};
float frameDt = 0.f;

constexpr float welcomeIn = 0.4f, welcomeHold = 5.f, welcomeOut = 0.45f;
bool welcoming = true;
float welcomeAt = 0.f;
float welcomeFade = 0.f;
bool welcomeDismissed = false;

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
    if (closeReset.exchange(false, std::memory_order_acq_rel)) {
        io.ClearInputKeys();
        io.ClearInputMouse();
        batch.clear();
        return;
    }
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
    if (GetClientRect(hwnd, &r) && r.right > 0 && r.bottom > 0)
        currentScale = std::clamp(std::min(float(r.right) / 1920.f, float(r.bottom) / 1080.f), 0.55f, 2.4f);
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
    if (skipCloseFade.exchange(false, std::memory_order_acq_rel) && !open) {
        shown = 0.f;
        return;
    }
    if (open) shown = std::min(1.f, shown + dt / 0.16f);
    else shown = std::max(0.f, shown - dt / 0.11f);
}

// opening the menu or requesting unload sends the card away smoothly without an alpha jump
void welcome() {
    welcomeAt += frameDt;
    if (open || client::unloadWaiting() || welcomeAt >= welcomeIn + welcomeHold) welcomeDismissed = true;
    if (welcomeDismissed) welcomeFade = std::max(0.f, welcomeFade - frameDt / welcomeOut);
    else welcomeFade = std::min(1.f, welcomeFade + frameDt / welcomeIn);
    float alpha = welcomeDismissed ? welcomeFade * welcomeFade : ease(welcomeFade);
    float left = 1.f - std::clamp((welcomeAt - welcomeIn) / welcomeHold, 0.f, 1.f);
    if (alpha > 0.f) theme::welcome(alpha, left, welcomeAt);
    welcoming = !welcomeDismissed || welcomeFade > 0.f;
}

void trackMouse() {
    auto& io = ImGui::GetIO();
    if (!open && !display::confirmPending()) {
        io.MouseDrawCursor = false;
        return;
    }
    POINT p;
    if (!legacyMouse() && GetCursorPos(&p) && ScreenToClient(hwnd, &p)) io.AddMousePosEvent(float(p.x), float(p.y));
    // in game the cursor is hidden, so the menu draws its own; on the game's menus Windows already shows one
    io.MouseDrawCursor = input::gameHasMouse();
}

}

void prepare() {
    theme::prefetchFonts();
    frost::install();
    if (!ImGui_ImplDX11_PrepareShaders()) logger::warn("menu shaders could not be compiled ahead, the overlay tries again when it attaches");
}

bool init(HWND window, ID3D11Device* device, ID3D11DeviceContext* context) {
    if (ready) {
        if (!bound) {
            bool ok = ImGui_ImplDX11_Init(device, context);
            if (ok) {
                currentDevice = device;
                bound = true;
            }
            return ok;
        }
        return true;
    }
    hwnd = window;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    bool win32Ok = ImGui_ImplWin32_Init(window);
    if (!win32Ok || !ImGui_ImplDX11_Init(device, context)) {
        logger::error("imgui setup failed");
        if (win32Ok) ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    clip::install();
    currentDevice = device;
    QueryPerformanceFrequency(&qpf);
    QueryPerformanceCounter(&last);
    updateScale();
    if (!input::install(window)) logger::warn("menu key unavailable, the window could not be hooked");
    bound = true;
    ready = true;
    logger::info("menu ready");
    return true;
}

bool frame() {
    if (!ready || !bound) return false;
    input::Ours ours;
    animate();
    updateScale();
    drain();
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    auto& io = ImGui::GetIO();
    io.DeltaTime = std::clamp(io.DeltaTime, 1e-4f, 0.1f);
    trackMouse();
    // A fault the crash guard caught in the MinGW build jumps past the catch below, so that frame never ended;
    // EndFrame's error recovery pops what it left pushed before the next frame starts.
    if (ImGui::GetCurrentContext()->WithinFrameScope) ImGui::EndFrame();
    ImGui::NewFrame();
    // an exception out of a module would leave windows and the font pushed; EndFrame unwinds ImGui's stacks so the
    // next NewFrame starts clean
    try {
        ImGui::PushFont(theme::regular(), 15.f * currentScale);
        theme::frame();
        about::greet();
        for (Module* m : modules::applyToggles()) toast::switched(m);
        // the editor shows samples of every display, so the live ones stay out of the way meanwhile, and so does the
        // one a menu slider shows at its spot
        bool editing = open && hud::editing();
        hud::frame();
        if (!editing) modules::frame(ImGui::GetBackgroundDrawList(), hud::previewing());
        if (welcoming) welcome();
        if (shown > 0.f && !editing) theme::menu(ease(shown));
        else frost::rest();
        display::drawConfirmOverlay();
        bind::endFrame();
        toast::frame();
        if (client::unloadWaiting()) theme::notice(i18n::tr("Press Esc and Facet unloads without turning your view"));
        ImGui::PopFont();
    } catch (...) {
        ImGui::EndFrame();
        throw;
    }
    ImGui::Render();
    config::flushSnapshot(!open || !ImGui::IsMouseDown(ImGuiMouseButton_Left));
    textInput.store(open && io.WantTextInput, std::memory_order_relaxed);
    ImDrawData* dd = ImGui::GetDrawData();
    vertices.store(dd ? dd->TotalVtxCount : 0, std::memory_order_relaxed);
    if (!dd || dd->TotalVtxCount <= 0) return false;
    ImGui_ImplDX11_RenderDrawData(dd);
    return true;
}

// the device went away; the window side and the menu state stay, init() binds the next device
void unbind() {
    if (!bound.exchange(false)) return;
    currentDevice = nullptr;
    ImGui_ImplDX11_Shutdown();
}

void shutdown() {
    if (ready.exchange(false)) {
        textInput.store(false, std::memory_order_relaxed);
        unbind();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
    }
    ImGui_ImplDX11_ReleaseShaders();
}

bool wantsFrame() {
    bool want = ready && bound &&
                (open || shown > 0.f || welcoming || display::confirmPending() || modules::anyDraws() || modules::togglesPending() || toast::active() || client::unloadWaiting());
    if (!want) {
        vertices.store(0, std::memory_order_relaxed);
        QueryPerformanceCounter(&last);
    }
    return want;
}

bool menuOpen() { return open; }
unsigned timesOpened() { return opened.load(std::memory_order_relaxed); }
bool capturing() { return open || closing || display::confirmPending(); }
bool typing() { return textInput.load(std::memory_order_relaxed); }

void toggleMenu(bool on) {
    if (on && (!ready || !bound)) {
        // opening without a frame would only lock the game's input behind an invisible menu
        static bool told = false;
        if (!std::exchange(told, true)) logger::warn("menu key pressed, but the overlay has not drawn a frame yet");
        return;
    }
    if (on) {
        if (closing.load(std::memory_order_acquire)) return;
        bool expected = false;
        if (!open.compare_exchange_strong(expected, true)) return;
        opened.fetch_add(1, std::memory_order_relaxed);
        skipCloseFade.store(false, std::memory_order_relaxed);
        static bool told = false;
        if (!std::exchange(told, true)) logger::info("menu opened");
        input::freeCursor();
        return;
    }
    if (!open.load(std::memory_order_acquire)) return;
    if (closing.exchange(true, std::memory_order_acq_rel)) return;
    textInput.store(false, std::memory_order_relaxed);
    if (hud::editing()) skipCloseFade.store(true, std::memory_order_relaxed);
    input::captureKey(nullptr);
    // Restore cursor position and clip while the menu still counts as open, so the game never sees a
    // frame with released input and an unclipped cursor.
    input::returnCursor();
    hud::edit(false);
    closeReset.store(true, std::memory_order_release);
    open.store(false, std::memory_order_release);
    closing.store(false, std::memory_order_release);
}

bool wndProc(HWND, UINT msg, WPARAM wp, LPARAM lp) {
    if (!ready) return false;
    bool mouse = msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST;
    bool key = (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) || msg == WM_CHAR;
    if (msg == WM_KILLFOCUS || msg == WM_SETFOCUS) {
        push(msg, wp, lp);
        return false;
    }
    if (!open && !display::confirmPending()) return false;
    if (mouse) legacyMouseAt = GetTickCount64();
    if (mouse || key) push(msg, wp, lp);
    return mouse || key || msg == WM_INPUT;
}

void mouseButton(int button, bool down) {
    if ((open || display::confirmPending()) && !legacyMouse()) push(rawButton, WPARAM(button), down);
}

void mouseWheel(float notches) {
    if ((open || display::confirmPending()) && !legacyMouse()) push(rawWheel, WPARAM(intptr_t(notches * 120.f)), 0);
}

int lastVertices() { return vertices.load(std::memory_order_relaxed); }
float scale() { return currentScale; }
ID3D11Device* device() { return bound ? currentDevice : nullptr; }

}

static const i18n::Entry german[] = {
    {"Press Esc and Facet unloads without turning your view", "Drück Esc, dann entlädt sich Facet, ohne dass sich deine Sicht dreht"},
};
static const i18n::Table table(german);
