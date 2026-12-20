#pragma once

#include <string>

// The clipboard is only opened on Facet's worker. EmptyClipboard and GetClipboardData send messages to whichever window
// owns the clipboard, and that can be the game's own window while its thread waits for the render thread.
namespace clip {

// queues text for the clipboard
void put(std::string text);
// the clipboard's text as the worker last read it; empty while the menu is closed
std::string text();
// goes up whenever that text changes
unsigned version();
// on Facet's worker: writes what was queued and, while the menu is open, reads the clipboard again once it changed
void tick(bool menuOpen);
// routes ImGui's clipboard calls (Ctrl+C and Ctrl+V in text fields, code buttons) through the worker
void install();

}
