#pragma once

#include <string>

class Module;

// Small cards in the lower right corner that come and go by themselves, for a module a key switched and for news.
// Everything runs on the render thread.
namespace toast {

// the module's title and whether it is on now; a second switch while its card shows updates that card
void switched(const Module* m);
// a card with a title and one line under it, `delay` seconds from now
void say(std::string title, std::string line, float delay = 0.f);
// cards waiting or showing, so the overlay keeps drawing frames for them
bool active();
void frame();
// the key notices can be turned off on the Info page
bool notices();
void setNotices(bool on);

}
