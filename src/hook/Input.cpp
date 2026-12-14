#include "Input.hpp"
#include "Hook.hpp"
#include "core/Client.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "ui/Hud.hpp"
#include "ui/Ui.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <mutex>
#include <utility>

namespace input {

static std::mutex installLock;
static bool installed = false;
static HWND target = nullptr;
static std::atomic<WNDPROC> original{nullptr};
static std::array<std::atomic<bool>, 256> keys{};
static std::atomic<int> openKey{VK_RSHIFT};
static std::atomic<void (*)(int)> keyCallback{nullptr};
static thread_local int oursDepth = 0;

using ClipCursorFn = BOOL(WINAPI*)(const RECT*);
using SetCursorPosFn = BOOL(WINAPI*)(int, int);
using GetCursorPosFn = BOOL(WINAPI*)(LPPOINT);
using KeyStateFn = SHORT(WINAPI*)(int);
using RawDataFn = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
using PeekFn = BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT, UINT);
static ClipCursorFn oClipCursor = nullptr;
static SetCursorPosFn oSetCursorPos = nullptr;
static GetCursorPosFn oGetCursorPos = nullptr;
static KeyStateFn oGetAsyncKeyState = nullptr;
static KeyStateFn oGetKeyState = nullptr;
static RawDataFn oGetRawInputData = nullptr;
static PeekFn oPeekMessage = nullptr;

Ours::Ours() { oursDepth++; }
Ours::~Ours() { oursDepth--; }

static bool blocking() { return oursDepth == 0 && ui::capturing(); }

static std::atomic<ULONGLONG> holdUntil{0};
static std::atomic<int> held{0};
static std::atomic<bool> rightSeen{false};
// renewed every tick, so a world left or a hook that stops calling never leaves the button held
constexpr ULONGLONG holdMs = 150;

static std::atomic<bool (*)(int)> clickTest{nullptr};
static std::array<std::atomic<bool>, 2> pressDown{};
static std::array<std::atomic<bool>, 2> pressEaten{};
// a release is only kept from a channel that also lost the press
static std::array<std::atomic<bool>, 2> wmEaten{};
static std::array<std::atomic<bool>, 2> rawEaten{};
static std::atomic<int> eatenClicks{0};

static int resolveVk(WPARAM wp, LPARAM lp) {
    int vk = int(wp);
    UINT scan = (lp >> 16) & 0xFF;
    bool extended = (lp >> 24) & 1;
    if (vk == VK_SHIFT) {
        int ex = int(MapVirtualKeyW(scan, MAPVK_VSC_TO_VK_EX));
        return ex ? ex : vk;
    }
    if (vk == VK_CONTROL) return extended ? VK_RCONTROL : VK_LCONTROL;
    if (vk == VK_MENU) return extended ? VK_RMENU : VK_LMENU;
    return vk;
}

static bool isMouse(UINT msg) { return (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || msg == WM_INPUT || (msg >= 0x0240 && msg <= 0x0253); }
static bool isKey(UINT msg) { return msg >= WM_KEYFIRST && msg <= WM_KEYLAST; }
static bool isKeyTransition(UINT msg) { return msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP; }

// key releases that belong to a press the game never saw are kept from it too
static std::array<bool, 256> eatenByFacet{};
static std::array<bool, 256> eatenByUi{};

static void raw(LPARAM lp) {
    UINT size = 0;
    GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER));
    if (!size || size > 1024) return;
    alignas(8) BYTE buf[1024];
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) != size) return;
    if (size < offsetof(RAWINPUT, data.mouse) + sizeof(RAWMOUSE)) return;
    auto* in = reinterpret_cast<RAWINPUT*>(buf);
    if (in->header.dwType != RIM_TYPEMOUSE) return;
    auto& m = in->data.mouse;
    // the game takes raw mouse input, so the menu gets its clicks and wheel from here as well
    static constexpr USHORT down[] = {RI_MOUSE_LEFT_BUTTON_DOWN, RI_MOUSE_RIGHT_BUTTON_DOWN, RI_MOUSE_MIDDLE_BUTTON_DOWN};
    static constexpr USHORT up[] = {RI_MOUSE_LEFT_BUTTON_UP, RI_MOUSE_RIGHT_BUTTON_UP, RI_MOUSE_MIDDLE_BUTTON_UP};
    for (int b = 0; b < 3; b++) {
        if (m.usButtonFlags & down[b]) ui::mouseButton(b, true);
        if (m.usButtonFlags & up[b]) ui::mouseButton(b, false);
    }
    if (m.usButtonFlags & RI_MOUSE_WHEEL) ui::mouseWheel(static_cast<short>(m.usButtonData) / 120.f);
}

static bool process(HWND w, UINT msg, WPARAM wp, LPARAM lp, LRESULT& result) {
    if (client::unloading()) return false;
    bool keepReleaseFromGame = false;
    if (isKeyTransition(msg)) {
        bool isDown = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
        bool repeat = isDown && ((lp >> 30) & 1);
        int vk = resolveVk(wp, lp);
        int idx = vk & 0xFF;
        keys[idx] = isDown;
        if (vk != int(wp)) keys[wp & 0xFF] = isDown;
        // the keys themselves are read in poll(); here the game is only kept from seeing them
        bool openActive = vk == openKey && (ui::menuOpen() ? !ui::typing() : gameMouse());
        bool facetKey = openActive || keyCallback.load() != nullptr || (vk == VK_ESCAPE && ui::menuOpen());
        if (isDown && ((!repeat && facetKey) || (repeat && eatenByFacet[idx]))) {
            eatenByFacet[idx] = true;
            return true;
        }
        if (!isDown && eatenByFacet[idx]) {
            eatenByFacet[idx] = false;
            return true;
        }
        if (!isDown && eatenByUi[idx]) {
            eatenByUi[idx] = false;
            keepReleaseFromGame = true;
        }
    }
    if (msg == WM_INPUT && ui::capturing()) raw(lp);
    if (msg == WM_KILLFOCUS) {
        for (auto& k : keys) k = false;
        eatenByFacet.fill(false);
        eatenByUi.fill(false);
    }
    bool take = ui::wndProc(w, msg, wp, lp);
    if (keepReleaseFromGame) return true;
    if (take && (isMouse(msg) || isKey(msg))) {
        if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) eatenByUi[resolveVk(wp, lp) & 0xFF] = true;
        result = msg == WM_INPUT ? DefWindowProcW(w, msg, wp, lp) : 0;
        return true;
    }
    return false;
}

static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    hook::Active active;
    WNDPROC next = original.load(std::memory_order_acquire);
    if (!next) return DefWindowProcW(w, msg, wp, lp);
    if (client::unloading()) return CallWindowProcW(next, w, msg, wp, lp);
    if ((msg == WM_RBUTTONDOWN || msg == WM_RBUTTONDBLCLK) && holdingUse()) return 0;
    if (msg >= WM_LBUTTONDOWN && msg <= WM_RBUTTONDBLCLK && guardingClicks()) {
        int b = msg >= WM_RBUTTONDOWN;
        bool press = msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDOWN || msg == WM_RBUTTONDBLCLK;
        bool eat = false;
        guard::call("click lock", [&] {
            if (press) {
                eat = swallowClick(b);
                if (eat) wmEaten[b] = true;
                return;
            }
            releaseClick(b);
            eat = wmEaten[b].exchange(false);
        });
        if (eat) return 0;
    }
    // mouse input only matters to Facet while the menu is open; otherwise the game gets it without a detour
    if ((msg == WM_INPUT || (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST)) && !ui::capturing()) return CallWindowProcW(next, w, msg, wp, lp);
    LRESULT result = 0;
    bool handled = false;
    guard::call("wndproc", [&] {
        Ours ours;
        handled = process(w, msg, wp, lp, result);
    });
    return handled ? result : CallWindowProcW(next, w, msg, wp, lp);
}

static std::mutex clipLock;
static RECT lastClip{};
static bool haveClip = false;

static BOOL WINAPI clipCursor(const RECT* r) {
    hook::Active active;
    RECT copy{};
    bool hasRect = false;
    if (r) {
        guard::call("clipCursor", [&] {
            copy = *r;
            hasRect = true;
        });
    }
    {
        std::scoped_lock g(clipLock);
        haveClip = hasRect;
        if (hasRect) lastClip = copy;
    }
    return oClipCursor(ui::menuOpen() ? nullptr : r);
}

// While the menu is open the game keeps seeing the cursor where it was when the menu opened, or where it last put
// it itself (a game that centres the cursor every frame would otherwise read the distance to the centre as motion
// on every frame), and the cursor is put back there when it closes, so neither moment reads as mouse motion.
static std::atomic<uint64_t> parked{0};
static std::atomic<bool> isParked{false};

static uint64_t pack(POINT p) { return uint64_t(uint32_t(p.x)) | uint64_t(uint32_t(p.y)) << 32; }
static POINT unpack(uint64_t v) { return {LONG(int32_t(uint32_t(v))), LONG(int32_t(uint32_t(v >> 32)))}; }

static BOOL WINAPI setCursorPos(int x, int y) {
    hook::Active active;
    if (!blocking()) return oSetCursorPos(x, y);
    if (isParked) parked = pack({x, y});
    return TRUE;
}

static BOOL WINAPI getCursorPos(LPPOINT p) {
    hook::Active active;
    if (!p || !blocking() || !isParked) return oGetCursorPos(p);
    *p = unpack(parked);
    return TRUE;
}

static bool heldKey(int vk) { return vk == VK_RBUTTON && oursDepth == 0 && holdingUse(); }

static SHORT guardedButton(int vk, SHORT state) {
    if ((vk != VK_LBUTTON && vk != VK_RBUTTON) || !guardingClicks()) return state;
    int b = vk == VK_RBUTTON;
    if (!(state & 0x8000)) {
        releaseClick(b);
        return state;
    }
    bool eat = false;
    guard::call("click lock", [&] { eat = swallowClick(b); });
    return eat ? 0 : state;
}

static SHORT WINAPI getAsyncKeyState(int vk) {
    hook::Active active;
    return blocking() || heldKey(vk) ? 0 : guardedButton(vk, oGetAsyncKeyState(vk));
}

static SHORT WINAPI getKeyState(int vk) {
    hook::Active active;
    return blocking() || heldKey(vk) ? 0 : guardedButton(vk, oGetKeyState(vk));
}

static UINT WINAPI getRawInputData(HRAWINPUT h, UINT cmd, LPVOID data, PUINT size, UINT header) {
    hook::Active active;
    UINT r = oGetRawInputData(h, cmd, data, size, header);
    if (!data || r == UINT(-1) || r < sizeof(RAWINPUTHEADER) || cmd != RID_INPUT) return r;
    bool block = blocking();
    bool hold = !block && oursDepth == 0 && holdingUse();
    bool lock = !block && guardingClicks();
    if (!block && !hold && !lock) return r;
    guard::call("rawInput", [&] {
        auto* in = static_cast<RAWINPUT*>(data);
        if (!block) {
            if (in->header.dwType != RIM_TYPEMOUSE || r < offsetof(RAWINPUT, data.mouse) + sizeof(RAWMOUSE)) return;
            USHORT& flags = in->data.mouse.usButtonFlags;
            if (hold) flags &= ~RI_MOUSE_RIGHT_BUTTON_DOWN;
            if (!lock) return;
            static constexpr USHORT down[] = {RI_MOUSE_LEFT_BUTTON_DOWN, RI_MOUSE_RIGHT_BUTTON_DOWN};
            static constexpr USHORT up[] = {RI_MOUSE_LEFT_BUTTON_UP, RI_MOUSE_RIGHT_BUTTON_UP};
            for (int b = 0; b < 2; b++) {
                if ((flags & down[b]) && swallowClick(b)) {
                    flags &= ~down[b];
                    rawEaten[b] = true;
                }
                if (flags & up[b]) {
                    releaseClick(b);
                    if (rawEaten[b].exchange(false)) flags &= ~up[b];
                }
            }
            return;
        }
        if (in->header.dwType == RIM_TYPEMOUSE && r >= offsetof(RAWINPUT, data.mouse) + sizeof(RAWMOUSE)) {
            in->data.mouse.lLastX = in->data.mouse.lLastY = 0;
            in->data.mouse.usButtonFlags &= RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_RIGHT_BUTTON_UP | RI_MOUSE_MIDDLE_BUTTON_UP |
                                            RI_MOUSE_BUTTON_4_UP | RI_MOUSE_BUTTON_5_UP;
            in->data.mouse.usButtonData = 0;
        } else if (in->header.dwType == RIM_TYPEKEYBOARD && r >= offsetof(RAWINPUT, data.keyboard) + sizeof(RAWKEYBOARD)) {
            in->data.keyboard.VKey = 0xFF;
            in->data.keyboard.MakeCode = 0;
            in->data.keyboard.Flags |= RI_KEY_BREAK;
        }
    });
    return r;
}

// The game pumps its own messages; with the menu open the input ones go through our handler and never reach it.
static BOOL WINAPI peekMessage(LPMSG m, HWND w, UINT lo, UINT hi, UINT remove) {
    hook::Active active;
    BOOL r = oPeekMessage(m, w, lo, hi, remove);
    if (!r || !(remove & PM_REMOVE) || !m || m->hwnd != target || oursDepth || !ui::capturing()) return r;
    if (!isKey(m->message) && !isMouse(m->message)) return r;
    LRESULT result = 0;
    bool handled = false;
    guard::call("pump", [&] {
        Ours ours;
        handled = process(m->hwnd, m->message, m->wParam, m->lParam, result);
    });
    if (!handled) return r;
    if (m->message == WM_KEYDOWN || m->message == WM_SYSKEYDOWN) TranslateMessage(m);
    m->message = WM_NULL;
    return r;
}

bool install(HWND window) {
    std::scoped_lock g(installLock);
    if (client::unloading() || installed || !window) return false;
    target = window;
    // pre-populate original before subclassing so a concurrent message on the window thread always sees a valid proc
    auto current = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(window, GWLP_WNDPROC));
    original.store(current, std::memory_order_release);
    auto prev = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(proc)));
    if (!prev) {
        original.store(nullptr, std::memory_order_release);
        target = nullptr;
        logger::error("window hook failed: {}", GetLastError());
        return false;
    }
    original.store(prev, std::memory_order_release);
    // this runs inside the game's Present, so all of them go in behind one thread freeze
    auto user32 = [](const char* name) { return hook::exported(L"user32.dll", name); };
    hook::installAll({
        hook::spec("ClipCursor", user32("ClipCursor"), clipCursor, &oClipCursor),
        hook::spec("SetCursorPos", user32("SetCursorPos"), setCursorPos, &oSetCursorPos),
        hook::spec("GetCursorPos", user32("GetCursorPos"), getCursorPos, &oGetCursorPos),
        hook::spec("GetAsyncKeyState", user32("GetAsyncKeyState"), getAsyncKeyState, &oGetAsyncKeyState),
        hook::spec("GetKeyState", user32("GetKeyState"), getKeyState, &oGetKeyState),
        hook::spec("GetRawInputData", user32("GetRawInputData"), getRawInputData, &oGetRawInputData),
        // GetMessageW stays alone: a game thread waits inside it and would return into the unloaded dll after Ctrl+End
        hook::spec("PeekMessageW", user32("PeekMessageW"), peekMessage, &oPeekMessage),
    });
    installed = true;
    return true;
}

bool uninstall() {
    HWND w = nullptr;
    WNDPROC orig = nullptr;
    {
        std::scoped_lock g(installLock);
        if (!installed) return true;
        w = target;
        orig = original.load(std::memory_order_acquire);
        if (!w || !orig || !IsWindow(w)) {
            installed = false;
            return true;
        }
        if (reinterpret_cast<WNDPROC>(GetWindowLongPtrW(w, GWLP_WNDPROC)) != proc) {
            // someone subclassed the window after us; taking ours out would cut them off too
            return false;
        }
        SetWindowLongPtrW(w, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(orig));
        installed = false;
    }
    RECT clip{};
    bool restoreClip = false;
    {
        std::scoped_lock g(clipLock);
        if (haveClip && lastClip.right > lastClip.left && lastClip.bottom > lastClip.top) {
            clip = lastClip;
            restoreClip = true;
        }
    }
    if (oClipCursor && restoreClip) oClipCursor(&clip);
    return true;
}

bool down(int vk) { return keys[vk & 0xFF]; }

void freeCursor() {
    if (!oGetCursorPos || !oClipCursor) return;
    POINT p{};
    bool got = oGetCursorPos(&p) != FALSE;
    parked = pack(p);
    isParked = got;
    {
        std::scoped_lock g(clipLock);
        if (!haveClip) {
            RECT cur{};
            if (GetClipCursor(&cur) && cur.right > cur.left && cur.bottom > cur.top) {
                int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
                int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
                if (cur.right - cur.left < vw || cur.bottom - cur.top < vh) {
                    lastClip = cur;
                    haveClip = true;
                }
            }
        }
    }
    oClipCursor(nullptr);
}

void returnCursor() {
    if (!oClipCursor) return;
    if (isParked.exchange(false) && oSetCursorPos) {
        POINT p = unpack(parked);
        oSetCursorPos(p.x, p.y);
    }
    RECT clip{};
    bool restoreClip = false;
    {
        std::scoped_lock g(clipLock);
        if (haveClip && lastClip.right > lastClip.left && lastClip.bottom > lastClip.top) {
            clip = lastClip;
            restoreClip = true;
        }
    }
    if (restoreClip) oClipCursor(&clip);
}

// In game the cursor is hidden and the camera follows the mouse. On the pause screen, in chat, the inventory or
// another client's menu the cursor shows, and the menu key is left alone there (Right Shift also types capitals).
bool gameHasMouse() {
    CURSORINFO ci{sizeof(ci)};
    if (!GetCursorInfo(&ci)) return true;
    return !(ci.flags & CURSOR_SHOWING) || !ci.hCursor;
}

// The game can take its keyboard through GameInput or raw input without legacy messages, so a WM_KEYDOWN for
// the menu key is not guaranteed. The key state is asked directly instead, while the game window has focus.
static std::atomic<bool> inGame{false};
static std::atomic<ULONGLONG> mouseSeenAt{0};

static bool gameInFront() {
    DWORD pid = 0;
    HWND front = GetForegroundWindow();
    return front && (GetWindowThreadProcessId(front, &pid), pid == GetCurrentProcessId());
}

bool gameMouse() { return inGame; }

void holdUse(bool on) {
    if (on) {
        holdUntil = GetTickCount64() + holdMs;
        return;
    }
    holdUntil = 0;
    rightSeen = false;
}

bool holdingUse() {
    ULONGLONG until = holdUntil.load(std::memory_order_relaxed);
    if (!until || GetTickCount64() >= until || !inGame || ui::capturing()) return false;
    // counted once per press: the game reads the button several times while it is down
    bool down = oGetAsyncKeyState && (oGetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    if (down && !rightSeen.exchange(true)) held++;
    if (!down) rightSeen = false;
    return true;
}

int heldUses() { return held; }

void guardClicks(bool (*test)(int)) {
    clickTest = test;
    if (test) return;
    for (int b = 0; b < 2; b++) pressDown[b] = pressEaten[b] = wmEaten[b] = rawEaten[b] = false;
}

bool guardingClicks() { return clickTest.load(std::memory_order_relaxed) && oursDepth == 0 && !inGame && !ui::capturing(); }

// Each input channel reports the press on its own, so the decision is made once, when the first one sees it, and
// the others follow it until the button is let go.
bool swallowClick(int b) {
    auto test = clickTest.load();
    if (!test || b < 0 || b > 1) return false;
    if (pressDown[b].load()) return pressEaten[b];
    bool eat = test(b);
    pressEaten[b] = eat;
    if (!pressDown[b].exchange(true) && eat) eatenClicks++;
    return eat;
}

void releaseClick(int b) {
    if (b < 0 || b > 1) return;
    pressDown[b] = false;
}

int swallowedClicks() { return eatenClicks; }

// poll() only looks every 10 ms, and a cursor that showed for a moment (the menu's free cursor over the title bar
// or another window, a screen just closed) is no game screen. Both are asked again on the reading's own thread.
bool gameScreen() {
    if (inGame || GetTickCount64() - mouseSeenAt.load() < 250) return false;
    return !gameInFront() || !gameHasMouse();
}

void poll() {
    static std::array<bool, 256> was{};
    static bool wasCapturing = false;
    if (!gameInFront()) {
        inGame = false;
        was.fill(false);
        wasCapturing = false;
        return;
    }
    inGame = gameHasMouse();
    if (inGame)
        for (auto& d : pressDown) d = false;
    if (inGame || ui::menuOpen()) mouseSeenAt = GetTickCount64();
    Ours ours;
    std::array<bool, 256> now{};
    auto cb = keyCallback.load();
    // each key is a call into the kernel; only the key picker needs all of them
    if (cb) {
        for (int vk = 0x08; vk < 0xFF; vk++) now[vk] = (GetAsyncKeyState(vk) & 0x8000) != 0;
        if (!wasCapturing) {
            wasCapturing = true;
            was = now;
            return;
        }
    } else {
        wasCapturing = false;
        for (int vk : {int(openKey), VK_ESCAPE, VK_END, VK_LCONTROL, VK_RCONTROL}) now[vk & 0xFF] = (GetAsyncKeyState(vk) & 0x8000) != 0;
    }
    auto pressed = [&](int vk) { return now[vk & 0xFF] && !was[vk & 0xFF]; };
    if (cb) {
        for (int vk = 0x08; vk < 0xFF; vk++) {
            // generic modifier codes come along with their left/right ones, which are the useful ones
            if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || !pressed(vk)) continue;
            if (keyCallback.compare_exchange_strong(cb, nullptr)) cb(vk == VK_ESCAPE ? 0 : vk);
            break;
        }
    } else if (pressed(openKey)) {
        if (ui::menuOpen()) {
            if (!ui::typing()) ui::toggleMenu(false);
        } else if (gameHasMouse()) {
            ui::toggleMenu(true);
        } else {
            static bool told = false;
            if (!std::exchange(told, true)) logger::info("menu key ignored while the game shows its cursor");
        }
    } else if (pressed(VK_ESCAPE) && ui::menuOpen()) {
        if (hud::editing()) hud::edit(false);
        else ui::toggleMenu(false);
    } else if (pressed(VK_END) && (now[VK_LCONTROL] || now[VK_RCONTROL])) {
        // Ctrl+End unloads; OderSo already has L, so Facet stays off it
        client::requestUnload();
    }
    was = now;
}

static bool disallowedMenuKey(int vk) {
    if (vk < 0x08 || vk >= 0xFF) return true;
    switch (vk) {
    case VK_END:
    case VK_ESCAPE:
    case VK_RETURN:
    case VK_BACK:
    case VK_TAB:
    case VK_F3:
    case VK_LWIN:
    case VK_RWIN:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case 'L':
    case 'C':
    case 'F': return true;
    default: return false;
    }
}

int menuKey() { return openKey; }
void setMenuKey(int vk) { openKey = disallowedMenuKey(vk) ? VK_RSHIFT : vk; }
void captureKey(void (*done)(int)) { keyCallback = done; }
bool capturingKey() { return keyCallback.load() != nullptr; }

}
