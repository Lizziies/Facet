#pragma once

#include <string>
#include <string_view>

// usage.ini in %LOCALAPPDATA%\Facet: the random id the anonymous usage count sends and the day it last counted
namespace usagefile {

struct State {
    std::string id;
    // yyyy-mm-dd in local time, empty before the first count
    std::string day;
};

State read(std::string_view text);
std::string write(const State& s);
// 32 lowercase hex digits, the only id the counter takes
bool validId(std::string_view id);
std::string hex(const unsigned char* bytes, size_t count);
// {"id":...,"version":...}; a version with other characters than the counter takes goes as "other"
std::string body(std::string_view id, std::string_view version);
// local builds carry no real version and are not counted
bool counts(std::string_view version);

}
