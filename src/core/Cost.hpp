#pragma once

// Where Facet's time goes: every outermost guarded hook body by its name and every module's drawing, summed
// lock-free on whichever thread ran it and logged once a minute under the frame line. A module that costs frames
// shows up by name while the player just plays.
namespace cost {

// `where` is a string that lives as long as Facet: a literal or a module's name
void add(const char* where, long long ticks);
// logs the minute's biggest costs, as milliseconds per presented frame and the worst single call, and starts over;
// Facet's worker
void flush(unsigned frames);

}
