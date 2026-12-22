#include "Input.hpp"
#include "Display.hpp"
#include "GameInput.hpp"
#include "Hook.hpp"
#include "Movement.hpp"
#include "Screens.hpp"
#include "core/Client.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "game/Camera.hpp"
#include "game/Memory.hpp"
#include "modules/Module.hpp"
#include "ui/Hud.hpp"
#include "ui/Tour.hpp"
#include "ui/Ui.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <mutex>
#include <utility>

namespace input {

static std::mutex installLock;
static bool installed = false;
static HWND target = nullptr;
static std::atomic<WNDPROC> original{nullptr};
static std::array<std::atomic<bool>, 256> keys{};
static std::array<std::atomic<bool>, 5> mouseButtons{};
static std::atomic<int> openKey{VK_RSHIFT};
static std::atomic<void (*)(int)> keyCallback{nullptr};
static thread_local int oursDepth = 0;

// Standalone module input hooks (Null Movement, Inventory Lock, Bow/Zoom mouse scale, Zoom wheel, FreeLook, Display Changer)
static std::atomic<bool> socdOn{false};
static std::atomic<bool> socdAd{true};
static std::atomic<bool> socdWs{false};
static std::atomic<int> socdMode{0}; // 0 = last key wins, 1 = neutral (both stop)
static std::atomic<bool> socdPauseSneak{false};
static std::atomic<int> latestX{0}, latestY{0};
static std::atomic<ULONGLONG> invKeyAt{0};
static std::atomic<int> invOpenMs{-1};
static std::atomic<bool> dropLockOn{false};
static std::atomic<int> dropLockVk{'Q'};
static std::atomic<bool> hotbarLockOn{false};
static std::atomic<bool> containerOpenHint{false};
static std::array<std::atomic<float>, 2> mouseScales{1.f, 1.f};
static std::atomic<bool> zoomWheelOn{false};
static std::atomic<void (*)(float)> zoomWheelCb{nullptr};

struct ActionSlot {
    std::atomic<int> vk{0};
    std::atomic<bool> hold{true};
    std::atomic<bool> enabled{false};
    std::atomic<bool> active{false};
    std::atomic<void (*)(bool)> cb{nullptr};
};
static std::array<ActionSlot, 4> actions{};

constexpr UINT displayCmdMsg = WM_APP + 0x4610;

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

// Presses for the CPS display, in QueryPerformanceCounter ticks, 64 a button. The game reads every WM_INPUT through
// GetRawInputData, so they come from its own reads at no extra cost. Should it read raw input another way, the window
// procedure reads the button flags itself once 64 WM_INPUTs went by unread, and without raw mouse input at all the
// button messages count.
static std::atomic<int> counting{0};
static std::array<std::array<std::atomic<long long>, 64>, 2> pressAt{};
static std::array<std::atomic<unsigned>, 2> pressNext{};
static std::atomic<bool> gameReadsRaw{false}, rawMouse{false};
static std::atomic<unsigned> unreadRaw{0};

// which of the three ways the presses come, logged when it changes
static std::atomic<int> clickSource{-1};

static void from(int source) {
    static constexpr const char* names[] = {"the game's raw input reads", "raw input the game leaves unread",
                                            "the window's button messages"};
    if (clickSource.exchange(source, std::memory_order_relaxed) != source) logger::info("clicks: counted from {}", names[source]);
}

static void pressed(int b) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    unsigned i = pressNext[b].fetch_add(1, std::memory_order_relaxed);
    pressAt[b][i % 64].store(now.QuadPart, std::memory_order_relaxed);
}

static bool countRaw(const RAWINPUT* in, UINT size, int source) {
    if (in->header.dwType != RIM_TYPEMOUSE || size < offsetof(RAWINPUT, data.mouse) + sizeof(RAWMOUSE)) return false;
    rawMouse.store(true, std::memory_order_relaxed);
    USHORT flags = in->data.mouse.usButtonFlags;
    if (!(flags & (RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN))) return true;
    from(source);
    if (flags & RI_MOUSE_LEFT_BUTTON_DOWN) pressed(0);
    if (flags & RI_MOUSE_RIGHT_BUTTON_DOWN) pressed(1);
    return true;
}

static void watchClicks(UINT msg, WPARAM, LPARAM lp) {
    if (msg == WM_INPUT) {
        if (unreadRaw.fetch_add(1, std::memory_order_relaxed) < 64) return;
        UINT size = 0;
        GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER));
        if (!size || size > 1024) return;
        alignas(8) BYTE buf[1024];
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) != size) return;
        countRaw(reinterpret_cast<RAWINPUT*>(buf), size, 1);
        return;
    }
    int b = msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK ? 0 : msg == WM_RBUTTONDOWN || msg == WM_RBUTTONDBLCLK ? 1 : -1;
    if (b < 0) return;
    from(2);
    pressed(b);
}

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

struct SocdEvent {
    int vk = 0;
    bool down = false;
};

struct SocdOut {
    bool pass = true;
    int split = 0;
    SocdEvent events[4]{};
    int count = 0;
    void add(int vk, bool down) {
        if (count < 4) events[count++] = {vk, down};
    }
};

static movement::KeyPair adPair, wsPair;

static void resetMovementPairs() { adPair.reset(); wsPair.reset(); }

static movement::KeyPair* movementPair(int vk, int& which, bool& xAxis) {
    if (vk == 'A') { which = 0; xAxis = true; return &adPair; }
    if (vk == 'D') { which = 1; xAxis = true; return &adPair; }
    if (vk == 'W') { which = 0; xAxis = false; return &wsPair; }
    if (vk == 'S') { which = 1; xAxis = false; return &wsPair; }
    which = -1;
    return nullptr;
}

static void resetPairForVk(int vk) {
    int which = -1;
    bool xAxis = false;
    if (movement::KeyPair* p = movementPair(vk, which, xAxis)) p->reset();
}

static void applyStep(SocdOut& out, const movement::Step& st, bool xAxis) {
    const int keys[2] = {xAxis ? 'A' : 'W', xAxis ? 'D' : 'S'};
    for (int i = 0; i < st.preCount; i++) out.add(keys[st.pre[i].which], st.pre[i].down);
    out.split = out.count;
    if (!st.pass) out.pass = false;
    for (int i = 0; i < st.postCount; i++) out.add(keys[st.post[i].which], st.post[i].down);
}

static void handleSocd(UINT msg, WPARAM wp, LPARAM lp, SocdOut& out) {
    bool down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
    bool repeat = down && ((lp >> 30) & 1);
    int vk = resolveVk(wp, lp);
    int which = -1;
    bool xAxis = false;
    movement::KeyPair* pair = movementPair(vk, which, xAxis);
    if (!pair) return;
    const bool axisOn = xAxis ? nullMovementAd() : nullMovementWs();
    const bool filter = axisOn && nullMovementOn() && gameMouse() && !ui::capturing() &&
                        !nullMovementPausedNow();
    if (!filter) {
        const bool live = gameMouse() && !ui::capturing();
        movement::Step st = pair->passthrough(which, down, repeat, live);
        if (live) applyStep(out, st, xAxis);
        else if (!st.pass) out.pass = false;
        return;
    }
    movement::Step st = pair->onEvent(which, down, repeat, nullMovementMode() == 1);
    if (st.filtered) reportMovement(xAxis);
    applyStep(out, st, xAxis);
}

static LPARAM syntheticKeyLParam(int vk, bool down) {
    UINT scan = UINT(MapVirtualKeyW(UINT(vk), MAPVK_VK_TO_VSC)) & 0xFF;
    LPARAM lp = 1 | (LPARAM(scan) << 16);
    if (!down) lp |= (LPARAM(1) << 30) | (LPARAM(1) << 31);
    return lp;
}

static bool process(HWND w, UINT msg, WPARAM wp, LPARAM lp, LRESULT& result, SocdOut* socd) {
    if (client::unloading()) return false;
    bool keepReleaseFromGame = false;
    bool socdCandidate = false;
    if (isKeyTransition(msg)) {
        bool isDown = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
        bool repeat = isDown && ((lp >> 30) & 1);
        int vk = resolveVk(wp, lp);
        int idx = vk & 0xFF;
        setLiveKey(idx, isDown);
        if (vk != int(wp)) keys[wp & 0xFF] = isDown;
        // the keys themselves are read in poll(); here the game is only kept from seeing them
        bool openActive = vk == openKey && (ui::menuOpen() ? !ui::typing() : gameMouse());
        bool blockKey = !ui::capturing() && shouldBlockKey(vk);
        bool facetKey = openActive || blockKey || keyCallback.load() != nullptr || (vk == VK_ESCAPE && ui::menuOpen());
        if (isDown && ((!repeat && facetKey) || (repeat && eatenByFacet[idx]))) {
            eatenByFacet[idx] = true;
            resetPairForVk(vk);
            return true;
        }
        if (!isDown && eatenByFacet[idx]) {
            eatenByFacet[idx] = false;
            resetPairForVk(vk);
            return true;
        }
        if (!isDown && eatenByUi[idx]) {
            eatenByUi[idx] = false;
            keepReleaseFromGame = true;
            resetPairForVk(vk);
        }
        socdCandidate = !keepReleaseFromGame;
    }
    if (msg == WM_INPUT && ui::capturing()) raw(lp);
    if (msg == WM_KILLFOCUS) {
        for (auto& k : keys) k = false;
        for (auto& b : mouseButtons) b = false;
        eatenByFacet.fill(false);
        eatenByUi.fill(false);
        resetMovementPairs();
    }
    bool take = ui::wndProc(w, msg, wp, lp);
    if (keepReleaseFromGame) return true;
    if (take && (isMouse(msg) || isKey(msg))) {
        if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) eatenByUi[resolveVk(wp, lp) & 0xFF] = true;
        if (isKeyTransition(msg)) resetPairForVk(resolveVk(wp, lp));
        result = msg == WM_INPUT ? DefWindowProcW(w, msg, wp, lp) : 0;
        return true;
    }
    // the pump sees a message before it is dispatched to proc, so only proc may move the key pairs
    if (socdCandidate && socd) guard::call("null movement keys", [&] { handleSocd(msg, wp, lp, *socd); });
    return false;
}

static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    hook::Active active;
    WNDPROC next = original.load(std::memory_order_acquire);
    if (!next) return DefWindowProcW(w, msg, wp, lp);
    if (client::unloading()) return CallWindowProcW(next, w, msg, wp, lp);
    if (msg == displayCmdMsg) {
        guard::call("display cmd", [&] {
            if (wp == 1) display::onActivateApp(w, lp != 0);
            else display::handleWindowCommand(w);
        });
        return 0;
    }
    if (msg == WM_ACTIVATEAPP) {
        guard::call("display focus", [&] { display::onActivateApp(w, wp != 0); });
    } else if (msg == WM_DISPLAYCHANGE) {
        display::invalidateCache();
        resetClipCache();
    } else if (msg == WM_SIZE) {
        resetClipCache();
    } else if (msg == WM_DESTROY) {
        guard::call("display destroy", [&] { display::onDestroy(w); });
    }
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) mouseButtons[0].store(true, std::memory_order_relaxed);
    else if (msg == WM_LBUTTONUP) mouseButtons[0].store(false, std::memory_order_relaxed);
    else if (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONDBLCLK) mouseButtons[1].store(true, std::memory_order_relaxed);
    else if (msg == WM_RBUTTONUP) mouseButtons[1].store(false, std::memory_order_relaxed);
    else if (msg == WM_MBUTTONDOWN || msg == WM_MBUTTONDBLCLK) mouseButtons[2].store(true, std::memory_order_relaxed);
    else if (msg == WM_MBUTTONUP) mouseButtons[2].store(false, std::memory_order_relaxed);
    if (msg == WM_MOUSEWHEEL && !ui::capturing() && gameMouse() && zoomWheelActive()) {
        guard::call("zoom wheel", [&] { fireZoomWheel(float(GET_WHEEL_DELTA_WPARAM(wp)) / 120.f); });
        return 0;
    }
    // once the game is seen reading raw input, counting adds nothing to its messages
    bool countable = msg == WM_INPUT ? !gameReadsRaw.load(std::memory_order_relaxed)
                                     : msg >= WM_LBUTTONDOWN && msg <= WM_RBUTTONDBLCLK && !rawMouse.load(std::memory_order_relaxed);
    if (countable && counting.load(std::memory_order_relaxed) > 0 && !ui::capturing()) {
        Ours ours;
        guard::call("click count", [&] { watchClicks(msg, wp, lp); });
    }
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
    SocdOut socd;
    guard::call("wndproc", [&] {
        Ours ours;
        handled = process(w, msg, wp, lp, result, &socd);
    });
    if (handled) return result;
    if (socd.count || !socd.pass) {
        // the game's own procedure runs outside the guard, like every other message it gets
        LRESULT delivered = 0;
        auto send = [&](const SocdEvent& e) {
            delivered = CallWindowProcW(next, w, e.down ? WM_KEYDOWN : WM_KEYUP, WPARAM(e.vk), syntheticKeyLParam(e.vk, e.down));
        };
        for (int i = 0; i < socd.split; i++) send(socd.events[i]);
        if (socd.pass) delivered = CallWindowProcW(next, w, msg, wp, lp);
        for (int i = socd.split; i < socd.count; i++) send(socd.events[i]);
        return delivered;
    }
    return CallWindowProcW(next, w, msg, wp, lp);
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
        if (r) {
            lastClip = copy;
            haveClip = true;
        } else if (!ui::menuOpen()) {
            haveClip = false;
        }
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

int latestMovementKey(bool horizontal) {
    return (horizontal ? latestX : latestY).load(std::memory_order_relaxed);
}
static std::atomic<bool> movementSeen[2]{};
bool movementFiltered(bool horizontal) { return movementSeen[horizontal].load(std::memory_order_relaxed); }
void reportMovement(bool horizontal) {
    auto& seen = movementSeen[horizontal];
    if (!seen.load(std::memory_order_relaxed) && !seen.exchange(true))
        logger::info("null movement: filtered {}", horizontal ? "A+D" : "W+S");
}

static bool heldKey(int vk) {
    if (oursDepth) return false;
    if (vk == VK_RBUTTON) return holdingUse();
    if (!nullMovementOn() || !gameMouse() || nullMovementPausedNow()) return false;
    const bool xAxis = (vk == 'A' || vk == 'D') && nullMovementAd();
    const bool yAxis = (vk == 'W' || vk == 'S') && nullMovementWs();
    if (!xAxis && !yAxis) return false;
    const int other = xAxis ? (vk == 'A' ? 'D' : 'A') : (vk == 'W' ? 'S' : 'W');
    if (!liveKey(vk) || !liveKey(other)) return false;
    bool suppress = false;
    if (nullMovementMode() == 1) {
        suppress = true; // Neutral / Stop mode: both opposing keys suppressed
    } else {
        int newer = xAxis ? latestX.load(std::memory_order_relaxed) : latestY.load(std::memory_order_relaxed);
        suppress = newer && newer != vk;
    }
    if (suppress) reportMovement(xAxis);
    return suppress;
}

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
    if (!block && oursDepth == 0) {
        guard::call("rawInput observe", [&] {
            auto* in = static_cast<const RAWINPUT*>(data);
            if (in->header.dwType == RIM_TYPEMOUSE && r >= offsetof(RAWINPUT, data.mouse) + sizeof(RAWMOUSE)) {
                USHORT f = in->data.mouse.usButtonFlags;
                if (f & RI_MOUSE_LEFT_BUTTON_DOWN) mouseButtons[0].store(true, std::memory_order_relaxed);
                if (f & RI_MOUSE_LEFT_BUTTON_UP) mouseButtons[0].store(false, std::memory_order_relaxed);
                if (f & RI_MOUSE_RIGHT_BUTTON_DOWN) mouseButtons[1].store(true, std::memory_order_relaxed);
                if (f & RI_MOUSE_RIGHT_BUTTON_UP) mouseButtons[1].store(false, std::memory_order_relaxed);
                if (f & RI_MOUSE_MIDDLE_BUTTON_DOWN) mouseButtons[2].store(true, std::memory_order_relaxed);
                if (f & RI_MOUSE_MIDDLE_BUTTON_UP) mouseButtons[2].store(false, std::memory_order_relaxed);
                if (counting.load(std::memory_order_relaxed) > 0 && countRaw(in, r, 0))
                    gameReadsRaw.store(true, std::memory_order_relaxed);
            }
        });
    }
    bool hold = !block && oursDepth == 0 && holdingUse();
    bool lock = !block && guardingClicks();
    float flX = 1.f, flY = 1.f;
    bool flCap = !block && oursDepth == 0 && gameMouse() && camera::freeLookScale(flX, flY);
    bool zwCap = !block && oursDepth == 0 && gameMouse() && zoomWheelActive();
    float mScale = (!block && oursDepth == 0 && gameMouse()) ? (camera::turnDeltaObserved() ? (camera::bowUsesTurn() ? 1.f : bowScale()) : mouseScale()) : 1.f;
    bool scaleActive = std::fabs(mScale - 1.f) > 0.001f;
    if (!block && !hold && !lock && !flCap && !zwCap && !scaleActive) return r;
    guard::call("rawInput", [&] {
        auto* in = static_cast<RAWINPUT*>(data);
        if (!block) {
            if (in->header.dwType != RIM_TYPEMOUSE || r < offsetof(RAWINPUT, data.mouse) + sizeof(RAWMOUSE)) return;
            if (flCap && (in->data.mouse.lLastX || in->data.mouse.lLastY)) {
                static thread_local double flRemX = 0.0, flRemY = 0.0;
                double sx = double(in->data.mouse.lLastX) * double(flX) + flRemX;
                double sy = double(in->data.mouse.lLastY) * double(flY) + flRemY;
                LONG ix = LONG(std::trunc(sx)), iy = LONG(std::trunc(sy));
                flRemX = sx - double(ix);
                flRemY = sy - double(iy);
                in->data.mouse.lLastX = ix;
                in->data.mouse.lLastY = iy;
            } else if (scaleActive && (in->data.mouse.lLastX || in->data.mouse.lLastY)) {
                static thread_local double rawRemX = 0.0, rawRemY = 0.0;
                camera::noteDeviceScale();
                camera::reportBowMotion("RawInput");
                double sx = double(in->data.mouse.lLastX) * double(mScale) + rawRemX;
                double sy = double(in->data.mouse.lLastY) * double(mScale) + rawRemY;
                LONG ix = LONG(std::trunc(sx)), iy = LONG(std::trunc(sy));
                rawRemX = sx - double(ix);
                rawRemY = sy - double(iy);
                in->data.mouse.lLastX = ix;
                in->data.mouse.lLastY = iy;
            }
            USHORT& flags = in->data.mouse.usButtonFlags;
            if (zwCap && (flags & RI_MOUSE_WHEEL)) {
                fireZoomWheel(float(static_cast<short>(in->data.mouse.usButtonData)) / 120.f);
                flags &= ~RI_MOUSE_WHEEL;
                in->data.mouse.usButtonData = 0;
            }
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
        handled = process(m->hwnd, m->message, m->wParam, m->lParam, result, nullptr);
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

static bool gameInFront();

void returnCursor() {
    if (!oClipCursor) return;
    const bool front = gameInFront();
    RECT client{};
    bool haveClient = false;
    if (target && IsWindow(target)) {
        RECT c{};
        if (GetClientRect(target, &c) && c.right > c.left && c.bottom > c.top) {
            POINT tl{c.left, c.top}, br{c.right, c.bottom};
            if (ClientToScreen(target, &tl) && ClientToScreen(target, &br)) {
                client = {tl.x, tl.y, br.x, br.y};
                haveClient = client.right > client.left && client.bottom > client.top;
            }
        }
    }
    RECT mon{};
    const bool haveMon = currentMonitor(mon);
    auto clipRect = [](RECT r, const RECT& b) {
        if (r.left < b.left) r.left = b.left;
        if (r.top < b.top) r.top = b.top;
        if (r.right > b.right) r.right = b.right;
        if (r.bottom > b.bottom) r.bottom = b.bottom;
        return r;
    };
    auto valid = [](const RECT& r) { return r.right > r.left && r.bottom > r.top; };
    auto area = [&valid](const RECT& r) -> long long {
        if (!valid(r)) return 0;
        return (static_cast<long long>(r.right) - r.left) * (static_cast<long long>(r.bottom) - r.top);
    };
    if (haveClient && haveMon) client = clipRect(client, mon);
    if (haveClient && !valid(client)) haveClient = false;

    const bool gotParked = isParked.exchange(false);
    const POINT parkedPoint = unpack(parked);

    RECT clip{};
    bool have = false;
    {
        std::scoped_lock g(clipLock);
        if (haveClip && lastClip.right > lastClip.left && lastClip.bottom > lastClip.top) {
            clip = lastClip;
            have = true;
        }
    }
    if (have && haveMon) clip = clipRect(clip, mon);
    if (have && !valid(clip)) have = false;
    // A saved clip that no longer covers the current client area is stale (window resized or a previous
    // game screen uncapped the cursor): fall back to the live client rectangle below.
    if (have && haveClient) {
        RECT inter = clipRect(clip, client);
        if (area(inter) * 2 < area(client)) have = false;
        else clip = inter;
    }
    if (!have && haveClient && front) {
        clip = client;
        have = true;
    }
    // Never trap the cursor in the game window while another window is in front. The game let go of it as well; it
    // sets a new clip when the player goes on playing.
    if (!front) {
        have = false;
        std::scoped_lock g(clipLock);
        haveClip = false;
    }

    if (have) {
        if (oSetCursorPos) {
            POINT p = parkedPoint;
            if (!gotParked || p.x < clip.left || p.x > clip.right || p.y < clip.top || p.y > clip.bottom)
                p = {(clip.left + clip.right) / 2, (clip.top + clip.bottom) / 2};
            oSetCursorPos(p.x, p.y);
        }
        oClipCursor(&clip);
        std::scoped_lock g(clipLock);
        lastClip = clip;
        haveClip = true;
    } else if (gotParked && oSetCursorPos && front) {
        oSetCursorPos(parkedPoint.x, parkedPoint.y);
    }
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
static Screens screens;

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

void countClicks(bool on) { counting.fetch_add(on ? 1 : -1); }

unsigned clicksSoFar(int b) { return b < 0 || b > 1 ? 0 : pressNext[size_t(b)].load(std::memory_order_relaxed); }

int clicksPerSecond(int b) {
    if (b < 0 || b > 1) return 0;
    static const long long second = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    // every slot is looked at, so a press being written while this runs costs at most that one press
    int n = 0;
    for (auto& at : pressAt[size_t(b)]) {
        long long t = at.load(std::memory_order_relaxed);
        if (t && now.QuadPart - t <= second) n++;
    }
    return n;
}

// poll() only looks every 10 ms, and a cursor that showed for a moment (the menu's free cursor over the title bar
// or another window, a screen just closed) is no game screen. Both are asked again on the reading's own thread.
bool gameScreen() {
    if (inGame || GetTickCount64() - screens.lastPlayed() < 250) return false;
    return !gameInFront() || !gameHasMouse();
}

bool menuScreen(unsigned holdMs) {
    if (!screens.open(GetTickCount64(), holdMs)) return false;
    if (screens.playing()) return true;
    // The way back into the game is looked for with every frame, not only with the next poll. All displays ask, so
    // the first one in a frame looks for them all.
    static std::atomic<uint32_t> stamp{0};
    static std::atomic<bool> back{false};
    const uint32_t frame = mem::frameStamp.load(std::memory_order_relaxed);
    if (stamp.exchange(frame, std::memory_order_relaxed) != frame) back = gameInFront() && gameHasMouse();
    return !back.load(std::memory_order_relaxed);
}

void poll() {
    static std::array<bool, 256> was{};
    static bool wasCapturing = false;
    // A menu left open behind another window would keep the game's cursor and input until the player came back. For a
    // moment no window at all is in front while two of them change places, so three looks have to agree.
    static int behind = 0;
    const bool front = gameInFront();
    behind = front ? 0 : std::min(behind + 1, 3);
    if (ui::menuOpen() && target && (behind == 3 || IsIconic(target))) ui::toggleMenu(false);
    if (!front) {
        if (inGame.exchange(false)) {
            for (int vk : {'A', 'D', 'W', 'S'}) setLiveKey(vk, false);
            latestX = latestY = 0;
        }
        screens.away();
        resetMovementPairs();
        was.fill(false);
        wasCapturing = false;
        for (auto& a : actions) {
            if (a.active.exchange(false, std::memory_order_acq_rel)) {
                if (auto fn = a.cb.load(std::memory_order_acquire)) fn(false);
            }
        }
        return;
    }
    const bool wasInGame = inGame.load(std::memory_order_relaxed);
    const bool nowInGame = gameHasMouse();
    inGame = nowInGame;
    if (wasInGame && !nowInGame && !ui::menuOpen() && !display::confirmPending()) {
        ULONGLONG at = invKeyAt.exchange(0, std::memory_order_relaxed);
        ULONGLONG nowMs = GetTickCount64();
        if (at && nowMs >= at && nowMs - at <= 1500) {
            int dt = int(nowMs - at);
            invOpenMs.store(dt, std::memory_order_relaxed);
            static std::atomic<int> loggedOpens{0};
            if (loggedOpens.fetch_add(1, std::memory_order_relaxed) < 5)
                logger::info("faster inventory: measured screen open {} ms", dt);
        }
    }
    if (inGame)
        for (auto& d : pressDown) d = false;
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
        for (auto* m : modules::all())
            if (int vk = m->bind()) now[vk & 0xFF] = (GetAsyncKeyState(vk) & 0x8000) != 0;
        for (auto& a : actions)
            if (a.enabled.load(std::memory_order_relaxed))
                if (int vk = a.vk.load(std::memory_order_relaxed)) now[vk & 0xFF] = (GetAsyncKeyState(vk) & 0x8000) != 0;
    }
    auto pressed = [&](int vk) { return now[vk & 0xFF] && !was[vk & 0xFF]; };
    const bool esc = !cb && pressed(VK_ESCAPE) && !display::confirmPending();
    screens.look(GetTickCount64(), nowInGame, esc, ui::menuOpen());
#ifdef FACET_SELFTEST
    static ULONGLONG closing = 0;
    static int told = 0;
    if (esc && !wasInGame && !ui::menuOpen()) closing = GetTickCount64();
    if (nowInGame && closing && told++ < 12)
        logger::info("screens: the game had the mouse back {} ms after Esc", GetTickCount64() - closing);
    if (nowInGame) closing = 0;
#endif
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
    } else if (pressed(VK_ESCAPE) && display::confirmPending()) {
        display::cancelConfirm();
    } else if (pressed(VK_ESCAPE) && ui::menuOpen()) {
        if (hud::editing()) hud::edit(false);
        else if (tour::active()) tour::skip();
        else ui::toggleMenu(false);
    } else if (pressed(VK_END) && (now[VK_LCONTROL] || now[VK_RCONTROL])) {
        // Ctrl+End unloads; OderSo already has L, so Facet stays off it
        client::requestUnload();
    }
    // module keys only count while playing, so typing in chat or a sign switches nothing
    if (!cb && inGame && !ui::menuOpen()) {
        auto& all = modules::all();
        for (size_t i = 0; i < all.size(); i++)
            if (int vk = all[i]->bind(); vk && vk != openKey && pressed(vk)) modules::requestToggle(i);
    }
    // Hold/toggle action keys (Zoom, FreeLook, Snaplook): active only in gameplay, cleanly released on screens/menu
    for (auto& a : actions) {
        auto fn = a.cb.load(std::memory_order_acquire);
        bool canRun = !cb && inGame && !ui::menuOpen() && a.enabled.load(std::memory_order_relaxed);
        int vk = a.vk.load(std::memory_order_relaxed);
        bool want = false;
        if (canRun && vk > 0) {
            if (a.hold.load(std::memory_order_relaxed)) want = now[vk & 0xFF];
            else {
                want = a.active.load(std::memory_order_relaxed);
                if (pressed(vk)) want = !want;
            }
        }
        if (a.active.exchange(want, std::memory_order_acq_rel) != want && fn) fn(want);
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
    case VK_RCONTROL: return true;
    default: return false;
    }
}

static std::atomic<int> chosenKey{0};
static std::atomic<const char* (*)(int)> clashCheck{nullptr};

int menuKey() { return openKey; }

void setMenuKey(int vk) {
    chosenKey = vk;
    refreshMenuKey();
}

void menuKeyClash(const char* (*clash)(int)) { clashCheck = clash; }

// A key picked under another main client may be one of this one's; Right Shift opens the menu until that changes.
void refreshMenuKey() {
    int vk = chosenKey;
    auto clash = clashCheck.load();
    int open = disallowedMenuKey(vk) || (clash && clash(vk)) ? VK_RSHIFT : vk;
    if (openKey.exchange(open) != open && open == VK_RSHIFT && vk && vk != VK_RSHIFT)
        logger::info("menu key: the saved key belongs to the main client or the game, Right Shift opens the menu");
}
void captureKey(void (*done)(int)) { keyCallback = done; }
void stopCapture(void (*done)(int)) { keyCallback.compare_exchange_strong(done, nullptr); }
bool capturingKey() { return keyCallback.load() != nullptr; }

void setLiveKey(int vk, bool isDown) {
    if (keys[vk & 0xFF].exchange(isDown, std::memory_order_relaxed) || !isDown) return;
    if (vk == 'A' || vk == 'D') latestX.store(vk, std::memory_order_relaxed);
    if (vk == 'W' || vk == 'S') latestY.store(vk, std::memory_order_relaxed);
    if (vk == 'E' && inGame.load(std::memory_order_relaxed) && !ui::menuOpen())
        invKeyAt.store(GetTickCount64(), std::memory_order_relaxed);
}
void setLiveMouse(int button, bool isDown) {
    if (button >= 0 && button < int(mouseButtons.size())) mouseButtons[size_t(button)].store(isDown, std::memory_order_relaxed);
}
bool liveKey(int vk) { return keys[vk & 0xFF].load(std::memory_order_relaxed); }
bool useButtonDown() {
    if (!gameMouse() || ui::capturing()) return false;
    return (oGetAsyncKeyState && (oGetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0) || liveMouse(1);
}
bool liveMouse(int button) {
    return button >= 0 && button < int(mouseButtons.size()) ? mouseButtons[size_t(button)].load(std::memory_order_relaxed) : false;
}

bool nullMovementAd() { return socdAd.load(std::memory_order_relaxed); }
void setNullMovement(bool on, bool includeWs, bool includeAd, int mode, bool pauseSneak) {
    socdAd.store(includeAd, std::memory_order_relaxed);
    socdWs.store(includeWs, std::memory_order_relaxed);
    socdMode.store(std::clamp(mode, 0, 1), std::memory_order_relaxed);
    socdPauseSneak.store(pauseSneak, std::memory_order_relaxed);
    socdOn.store(on, std::memory_order_release);
}
bool nullMovementOn() { return socdOn.load(std::memory_order_relaxed); }
bool nullMovementWs() { return socdWs.load(std::memory_order_relaxed); }
int nullMovementMode() { return socdMode.load(std::memory_order_relaxed); }
bool nullMovementPauseSneak() { return socdPauseSneak.load(std::memory_order_relaxed); }
bool nullMovementPausedNow() {
    if (!socdPauseSneak.load(std::memory_order_relaxed)) return false;
    return liveKey(VK_LSHIFT) || liveKey(VK_SHIFT) || liveKey(VK_RSHIFT);
}

void setDropLock(bool on, int dropVk) {
    dropLockVk.store(dropVk > 0 ? dropVk : 'Q', std::memory_order_relaxed);
    dropLockOn.store(on, std::memory_order_release);
}
void setHotbarLock(bool on) { hotbarLockOn.store(on, std::memory_order_release); }
void setContainerOpenHint(bool open) { containerOpenHint.store(open, std::memory_order_relaxed); }

bool hasKeyFilters() {
    return socdOn.load(std::memory_order_relaxed) || dropLockOn.load(std::memory_order_relaxed) ||
           hotbarLockOn.load(std::memory_order_relaxed);
}

bool shouldBlockKey(int vk) {
    const bool playing = inGame.load(std::memory_order_relaxed);
    const bool container = !playing && containerOpenHint.load(std::memory_order_relaxed);
    if (dropLockOn.load(std::memory_order_relaxed) && (playing || container)) {
        if (vk == dropLockVk.load(std::memory_order_relaxed)) return true;
    }
    if (hotbarLockOn.load(std::memory_order_relaxed) && container) {
        if ((vk >= '1' && vk <= '9') || (vk >= VK_NUMPAD1 && vk <= VK_NUMPAD9)) return true;
    }
    return false;
}

void setMouseScale(int source, float scale) {
    if (source < 0 || source >= int(mouseScales.size())) return;
    mouseScales[size_t(source)].store(std::clamp(scale, 0.05f, 3.f), std::memory_order_relaxed);
}

float zoomScale() { return mouseScales[0].load(std::memory_order_relaxed); }
float bowScale() { return mouseScales[1].load(std::memory_order_relaxed); }
float mouseScale() {
    return mouseScales[0].load(std::memory_order_relaxed) * mouseScales[1].load(std::memory_order_relaxed);
}

void setZoomWheel(bool active, void (*onWheel)(float)) {
    zoomWheelCb.store(onWheel, std::memory_order_release);
    zoomWheelOn.store(active, std::memory_order_release);
}
bool zoomWheelActive() { return zoomWheelOn.load(std::memory_order_acquire) && zoomWheelCb.load(std::memory_order_acquire) != nullptr; }
void fireZoomWheel(float notches) {
    if (auto fn = zoomWheelCb.load(std::memory_order_acquire)) fn(notches);
}


void setActionKey(int id, int vk, bool holdMode, bool enabled, void (*onState)(bool)) {
    if (id < 0 || id >= int(actions.size())) return;
    auto& a = actions[size_t(id)];
    a.cb.store(onState, std::memory_order_release);
    a.vk.store(vk, std::memory_order_relaxed);
    a.hold.store(holdMode, std::memory_order_relaxed);
    a.enabled.store(enabled, std::memory_order_release);
    if (!enabled && a.active.exchange(false, std::memory_order_acq_rel) && onState) onState(false);
}

HWND window() { return target; }

void resetClipCache() {
    // While the menu is open a late resize must not forget the clip saved when it opened; returnCursor()
    // validates it against the live client rectangle and uses that as fallback.
    if (ui::menuOpen()) return;
    {
        std::scoped_lock g(clipLock);
        haveClip = false;
    }
    isParked.store(false, std::memory_order_relaxed);
}

bool currentMonitor(RECT& bounds) {
    if (!target || !IsWindow(target)) return false;
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST), &info)) return false;
    bounds = info.rcMonitor;
    return true;
}

int lastInventoryOpenMs() { return invOpenMs.load(std::memory_order_relaxed); }

}
