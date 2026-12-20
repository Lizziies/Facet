#include "Chat.hpp"
#include "Memory.hpp"
#include "UiWork.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "hook/Hook.hpp"
#include "sig/Sigs.hpp"

#include <windows.h>

#include <array>
#include <atomic>
#include <cstring>
#include <string>

namespace gamechat {

namespace {

using AddChatFn = void (*)(uintptr_t, uintptr_t, float);
using HudTickFn = unsigned long long (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
using GuiAddMsgFn = void (*)(uintptr_t guiData, uintptr_t guiMessage, int flags);

AddChatFn oAddChat = nullptr;
HudTickFn oTick = nullptr;
GuiAddMsgFn oGuiAddMsg = nullptr;
bool installed = false;
bool guiInstalled = false;
int chatReset = -1, chatRebuild = -1;
int offGuiMsgText = 0x98;

std::atomic<DWORD> hudThread{0};
std::atomic<Listener> chatListener{nullptr};
std::atomic<Pacer> chatPacer{nullptr};
std::atomic<TickHook> chatTickHook{nullptr};
std::atomic<bool> liveReported{false};

struct SeenTick {
    uintptr_t controller = 0;
    ULONGLONG at = 0;
};
std::array<SeenTick, 4> seenTicks{};

struct Ticking {
    uintptr_t controller = 0;
    bool catchUp = false;
};
thread_local Ticking ticking{};

// MinGW uses libstdc++ whose std::string layout differs from MSVC's 32-byte SSO layout.
struct MsvcString {
    union {
        char inline_[16];
        const char* heap;
    } data{};
    size_t size = 0, capacity = 15;

    explicit MsvcString(const std::string& s) : size(s.size()) {
        if (s.size() < 16) {
            std::memcpy(data.inline_, s.c_str(), s.size() + 1);
        } else {
            data.heap = s.c_str();
            capacity = s.size();
        }
    }
};
static_assert(sizeof(MsvcString) == 32);

bool readMsvcString(uintptr_t s, std::string& out) {
    size_t size = 0, cap = 0;
    if (!mem::read(s + 0x10, size) || !mem::read(s + 0x18, cap) || size > 0x10000 || cap < 15 || cap > 0x100000)
        return false;
    if (size > cap) return false;
    uintptr_t chars = s;
    if (cap >= 16 && !mem::read(s, chars)) return false;
    if (!chars) return false;
    out.resize(size);
    return !size || mem::readBytes(chars, out.data(), size);
}

bool flagSet(uintptr_t controller, int at) { return at >= 0 && mem::get<uint8_t>(controller + uintptr_t(at), 0) != 0; }

bool tickedRecently(uintptr_t controller, ULONGLONG now) {
    SeenTick* slot = &seenTicks[0];
    for (auto& t : seenTicks) {
        if (t.controller == controller) {
            const bool fresh = now - t.at <= 250;
            t.at = now;
            return fresh;
        }
        if (t.at < slot->at) slot = &t;
    }
    *slot = {controller, now};
    return false;
}

// Primary capture hook: GuiData::_addMessage runs for EVERY incoming chat & system message,
// including messages typed by the player while the chat input screen is open.
void guiAddMsgDetour(uintptr_t guiData, uintptr_t guiMessage, int flags) {
    hook::Active hold;
    if (guiMessage && offGuiMsgText >= 0) {
        if (auto fn = chatListener.load(std::memory_order_acquire)) {
            guard::call("chat guiAddMessage", [&] {
                std::string text;
                if (!readMsvcString(guiMessage + uintptr_t(offGuiMsgText), text) || text.empty()) {
                    // Fallback: some message variants populate the alternate formatted string at +0xB8.
                    if (!readMsvcString(guiMessage + uintptr_t(offGuiMsgText) + 0x20, text)) return;
                }
                if (text.empty()) return;
                fn(text, 0.f, false);
                if (!liveReported.load(std::memory_order_relaxed) && !liveReported.exchange(true))
                    logger::info("chat: live message delivered to listener");
            });
        }
    }
    oGuiAddMsg(guiData, guiMessage, flags);
}

void addChatDetour(uintptr_t controller, uintptr_t textPtr, float seconds) {
    hook::Active hold;
    if (GetCurrentThreadId() != hudThread.load(std::memory_order_relaxed)) return oAddChat(controller, textPtr, seconds);
    const bool catchUp = ticking.controller != controller || ticking.catchUp;
    bool passToVanilla = true;
    if (auto fn = chatListener.load(std::memory_order_acquire)) {
        guard::call("chat listener", [&] {
            std::string text;
            if (readMsvcString(textPtr, text)) {
                // When GuiData::_addMessage is active, pass catchUp=true here so CleanChat does not duplicate
                // messages already delivered by GuiData::_addMessage, while still returning whether to hide vanilla.
                passToVanilla = fn(text, seconds, guiInstalled ? true : catchUp);
                if (!guiInstalled && !catchUp && !text.empty() && !liveReported.load(std::memory_order_relaxed) &&
                    !liveReported.exchange(true))
                    logger::info("chat: live message delivered to listener");
            }
        });
    }
    if (!passToVanilla) return;
    if (auto pacer = chatPacer.load(std::memory_order_acquire)) {
        bool queued = false;
        guard::call("chat pacer", [&] { queued = pacer(controller, textPtr, seconds, catchUp); });
        if (queued) return;
    }
    oAddChat(controller, textPtr, seconds);
}

unsigned long long tickDetour(uintptr_t controller, uintptr_t a, uintptr_t b, uintptr_t c) {
    hook::Active hold;
    const DWORD thread = GetCurrentThreadId();
    DWORD none = 0;
    if (!hudThread.compare_exchange_strong(none, thread) && none != thread) return oTick(controller, a, b, c);
    bool resetting = false, catchUp = false;
    guard::call("chat tick", [&] {
        resetting = flagSet(controller, chatReset) || flagSet(controller, chatRebuild);
        catchUp = !tickedRecently(controller, GetTickCount64()) || resetting;
    });
    if (auto fn = chatTickHook.load(std::memory_order_acquire)) {
        guard::call("chat tick hook", [&] { fn(controller, resetting, catchUp); });
    }
    const Ticking outer = ticking;
    ticking = {controller, catchUp};
#ifdef FACET_PLAYTEST
    LARGE_INTEGER s0, s1;
    QueryPerformanceCounter(&s0);
    const auto result = oTick(controller, a, b, c);
    QueryPerformanceCounter(&s1);
    uiwork::hudTick(s0.QuadPart, s1.QuadPart);
#else
    const auto result = oTick(controller, a, b, c);
#endif
    ticking = outer;
    return result;
}

} // namespace

void init() {
    chatReset = sigs::offset("hud.chatReset");
    chatRebuild = sigs::offset("hud.chatRebuild");
    offGuiMsgText = sigs::offset("guiMessage.text", 0x98);

    if (uintptr_t guiAt = sigs::address("GuiData::_addMessage")) {
        guiInstalled = hook::create("GuiData::_addMessage", reinterpret_cast<void*>(guiAt), guiAddMsgDetour, &oGuiAddMsg);
    }

    const char* addName = "HudScreenController::addChatMessage";
    const char* tickName = "HudScreenController::tick";
    uintptr_t addAt = sigs::address(addName), tickAt = sigs::address(tickName);
    if (!addAt || !tickAt) {
        logger::warn("chat: signature {} missing, vanilla suppression stays off", addAt ? tickName : addName);
        return;
    }
    if (!hook::create(tickName, reinterpret_cast<void*>(tickAt), tickDetour, &oTick)) return;
    if (!hook::create(addName, reinterpret_cast<void*>(addAt), addChatDetour, &oAddChat)) {
        hook::remove(reinterpret_cast<void*>(tickAt));
        return;
    }
    installed = true;
    logger::info("chat: shared hud hooks created (guiAddMessage {})", guiInstalled);
}

bool hooked() { return installed || guiInstalled; }
bool guiHooked() { return guiInstalled; }

void setListener(Listener fn) { chatListener.store(fn, std::memory_order_release); }

void setPacer(Pacer pacer, TickHook onTick) {
    chatPacer.store(pacer, std::memory_order_release);
    chatTickHook.store(onTick, std::memory_order_release);
}

void emitVanilla(uintptr_t controller, const std::string& text, float seconds) {
    if (!oAddChat) return;
    const MsvcString msvc(text);
    oAddChat(controller, reinterpret_cast<uintptr_t>(&msvc), seconds);
}

} // namespace gamechat
