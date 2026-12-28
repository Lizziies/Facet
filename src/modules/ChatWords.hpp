#pragma once

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace chatwords {

inline char low(char c) { return char(c >= 'A' && c <= 'Z' ? c + 32 : c); }

inline size_t find(std::string_view hay, std::string_view needle, size_t from = 0) {
    if (from > hay.size()) return std::string_view::npos;
    const auto at = std::search(hay.begin() + std::ptrdiff_t(from), hay.end(), needle.begin(), needle.end(), [](char a, char b) { return low(a) == low(b); });
    return at == hay.end() && !needle.empty() ? std::string_view::npos : size_t(at - hay.begin());
}

inline bool letterAt(std::string_view text, size_t at) {
    if (at >= text.size()) return false;
    while (at > 0 && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80) at--;
    const unsigned char c = static_cast<unsigned char>(text[at]);
    if (c < 0x80) return c == '_' || (c >= '0' && c <= '9') || (low(char(c)) >= 'a' && low(char(c)) <= 'z');
    return c >= 0xC3 && c < 0xE0;
}

inline bool holds(std::string_view text, std::string_view word) {
    if (word.empty()) return false;
    const bool opens = letterAt(word, 0), closes = letterAt(word, word.size() - 1);
    for (size_t at = find(text, word); at != std::string_view::npos; at = find(text, word, at + 1)) {
        const size_t end = at + word.size();
        if (!(opens && at > 0 && letterAt(text, at - 1)) && !(closes && letterAt(text, end))) return true;
    }
    return false;
}

inline std::vector<std::string> split(std::string_view text) {
    std::vector<std::string> out;
    while (!text.empty()) {
        const size_t end = text.find(',');
        std::string_view word = text.substr(0, end);
        while (!word.empty() && word.front() == ' ') word.remove_prefix(1);
        while (!word.empty() && word.back() == ' ') word.remove_suffix(1);
        if (word.size() > 1) out.emplace_back(word);
        if (end == std::string_view::npos) break;
        text.remove_prefix(end + 1);
    }
    return out;
}

inline bool holdsAny(std::string_view text, const std::vector<std::string>& words) {
    return std::ranges::any_of(words, [&](const std::string& w) { return holds(text, w); });
}

}
