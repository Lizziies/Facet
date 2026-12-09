#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace sigs {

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

}
