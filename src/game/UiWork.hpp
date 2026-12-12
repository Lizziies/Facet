#pragma once

#include <string>

// Playtest builds only: times the game's JSON UI work on 1.26.65.1 to find which part of it stalls the game thread.
namespace uiwork {

void install();
void minute();

// the timed UI calls of 2 ms or more that overlap [from, to], QueryPerformanceCounter ticks, longest first
std::string during(long long from, long long to);

}
