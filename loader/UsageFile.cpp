#include "UsageFile.hpp"

#include <algorithm>
#include <cctype>

namespace usagefile {

namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    return s;
}

bool validDay(std::string_view d) {
    if (d.size() != 10 || d[4] != '-' || d[7] != '-') return false;
    for (size_t i : {0, 1, 2, 3, 5, 6, 8, 9})
        if (!std::isdigit(static_cast<unsigned char>(d[i]))) return false;
    return true;
}

bool plainVersion(std::string_view v) {
    if (v.empty() || v.size() > 40 || !std::isdigit(static_cast<unsigned char>(v.front()))) return false;
    return std::ranges::all_of(v, [](char c) { return std::isdigit(static_cast<unsigned char>(c)) || (c >= 'a' && c <= 'z') || c == '.' || c == '-'; });
}

}

State read(std::string_view text) {
    State s;
    while (!text.empty()) {
        size_t end = text.find('\n');
        std::string_view line = trim(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (line.starts_with("id=") && validId(trim(line.substr(3)))) s.id = trim(line.substr(3));
        if (line.starts_with("day=") && validDay(trim(line.substr(4)))) s.day = trim(line.substr(4));
    }
    return s;
}

std::string write(const State& s) {
    std::string out = "id=" + s.id + "\n";
    if (!s.day.empty()) out += "day=" + s.day + "\n";
    return out;
}

bool validId(std::string_view id) {
    return id.size() == 32 && std::ranges::all_of(id, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::string hex(const unsigned char* bytes, size_t count) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < count; i++) {
        out += digits[bytes[i] >> 4];
        out += digits[bytes[i] & 15];
    }
    return out;
}

std::string body(std::string_view id, std::string_view version) {
    std::string v = plainVersion(version) ? std::string(version) : "other";
    return "{\"id\":\"" + std::string(id) + "\",\"version\":\"" + v + "\"}";
}

bool counts(std::string_view version) { return plainVersion(version); }

}
