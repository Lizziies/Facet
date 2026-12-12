#pragma once

#include <string>

// Playtest builds only: times the game's JSON UI work on 1.26.65.1 to find which part of it stalls the game thread.
namespace uiwork {

void install();
void minute();

// the timed UI calls of 2 ms or more that overlap [from, to], QueryPerformanceCounter ticks, longest first
std::string during(long long from, long long to);

// UI Boost hooks the hud tick itself and hands its timing here, QueryPerformanceCounter ticks
void hudTick(long long start, long long end);

// UI Boost sees every factory request of a scene and notes the hud text ones here
void asked(const char* factory, long long at);

// the hud texts requested from 2 s before a stall that began at `from` up to its end `to`, relative to `from`
std::string asksAround(long long from, long long to);

}
