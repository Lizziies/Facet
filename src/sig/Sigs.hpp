#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sigs {

struct Result {
    std::string name;
    // -1 for a pattern that does not parse
    int hits = 0;
    uintptr_t rva = 0;
};

struct Stats {
    std::string game;
    std::string matched;
    int found = 0;
    int total = 0;
};

// Signatures come from sigs.json in Facet's folder when it is there, otherwise from the copy built into the dll.
// An unknown game version uses the newest entry below it, so a small update often needs no change at all.
void load();
uintptr_t address(std::string_view name);
int offset(std::string_view name, int fallback = -1);
Stats stats();
// true when sigs.json has an entry for this exact Minecraft version
bool exact();
// every signature of the picked entry, as load() found it
std::vector<Result> results();

}
