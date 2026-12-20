#pragma once

class Module;

// The key that switches a module in game, picked on its page in the menu.
namespace bind {

// the row on a module's page: its key, and a button that waits for the next key
void row(Module* m);
// after the menu drew: a wait for a key ends once its page is gone
void endFrame();

}
