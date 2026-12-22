#pragma once

// The tour of the menu and its modules. It runs on the first opening of the menu and from the Info page, and draws
// only inside the open menu, so it costs nothing while the menu is closed.
namespace tour {

// render thread or input poll; it starts with the next menu frame
void start();
bool active();
// Esc ends it instead of closing the menu
void skip();
// from theme::menu, after the panels and the window
void draw();

#ifdef FACET_SHOTS
// screenshot builds show a given step
void jump(int step);
#endif

}
