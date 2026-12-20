#pragma once

#include <cstdint>
#include <functional>
#include <string>

// Single HudScreenController::addChatMessage and HudScreenController::tick dispatcher shared by UiBoost
// (burst pacing) and the Clean Chat module (capture, stacking, timestamps, optional vanilla suppression).
namespace gamechat {

// Runs on the game's HUD thread before UiBoost pacing.
// `catchUp` is true during chatReset/chatRebuild or HUD reopen replays, so Clean Chat avoids duplicate entries.
// Return false to suppress building the vanilla chat_item_factory element.
using Listener = bool (*)(const std::string& text, float seconds, bool catchUp);

// Optional pacer installed by UiBoost: returns true if the line was queued for a later frame.
using Pacer = bool (*)(uintptr_t controller, uintptr_t textPtr, float seconds, bool catchUp);
using TickHook = void (*)(uintptr_t controller, bool resetting, bool catchUp);

void init();
bool hooked();
bool guiHooked();

void setListener(Listener fn);
void setPacer(Pacer pacer, TickHook onTick);

// Calls the original HudScreenController::addChatMessage using the 32-byte MSVC std::string ABI layout.
void emitVanilla(uintptr_t controller, const std::string& text, float seconds);

}
