#pragma once

#include <string>

class Module;

// The keys a player gives a module on its page in the menu: the one that switches it and, for Zoom, FreeLook and
// Snaplook, the one it works with.
namespace bind {

// the row on a module's page: its key, and a button that waits for the next key
void row(Module* m);
// the same for the key a module works with; returns the new key once one is picked, else -1
int holdRow(Module* m, const char* label);
// why a key can't be the menu key as well, or empty
std::string takenBy(int vk);
// after the menu drew: a wait for a key ends once its page is gone
void endFrame();

}
