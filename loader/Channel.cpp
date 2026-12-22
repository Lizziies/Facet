#include "Channel.hpp"

#include <algorithm>
#include <charconv>
#include <sstream>

namespace channel {

std::string coreVersion(std::string v) {
    if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) v.erase(0, 1);
    if (auto suffix = v.find_first_of("-+"); suffix != std::string::npos) v.erase(suffix);
    return v;
}

std::vector<int> parseParts(std::string v) {
    if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) v.erase(0, 1);
    if (auto suffix = v.find_first_of("-+"); suffix != std::string::npos) {
        auto extra = v.substr(suffix + 1);
        if (extra.empty() || extra.front() == '.' || extra.back() == '.' || extra.find("..") != std::string::npos ||
            extra.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-+") != std::string::npos)
            return {};
        v.erase(suffix);
    }
    if (v.empty() || v.back() == '.') return {};
    std::vector<int> out;
    std::stringstream ss(v);
    std::string item;
    while (std::getline(ss, item, '.')) {
        if (item.empty()) return {};
        int value = 0;
        auto parsed = std::from_chars(item.data(), item.data() + item.size(), value);
        if (parsed.ec != std::errc{} || parsed.ptr != item.data() + item.size() || value < 0) return {};
        out.push_back(value);
    }
    return out;
}

bool isNewer(const std::string& candidate, const std::string& installed) {
    auto a = parseParts(candidate);
    auto b = parseParts(installed);
    if (a.empty()) return false;
    if (b.empty()) b = {0};
    size_t n = std::max(a.size(), b.size());
    a.resize(n, 0);
    b.resize(n, 0);
    if (a != b) return std::lexicographical_compare(b.begin(), b.end(), a.begin(), a.end());
    auto prerelease = [](const std::string& tag) {
        auto end = tag.find('+');
        auto dash = tag.find('-');
        return dash < end ? tag.substr(dash + 1, end - dash - 1) : std::string();
    };
    auto first = prerelease(candidate);
    auto second = prerelease(installed);
    if (first.empty() || second.empty()) return first.empty() && !second.empty();
    std::stringstream left(first), right(second);
    std::string x, y;
    while (std::getline(left, x, '.')) {
        if (!std::getline(right, y, '.')) return true;
        if (x == y) continue;
        bool xn = x.find_first_not_of("0123456789") == std::string::npos;
        bool yn = y.find_first_not_of("0123456789") == std::string::npos;
        if (xn != yn) return !xn;
        if (xn && x.size() != y.size()) return x.size() > y.size();
        return x > y;
    }
    return false;
}

bool isBeta(std::string_view version) {
    auto dash = version.find('-');
    if (dash == std::string_view::npos) return false;
    auto suffix = version.substr(dash + 1);
    return suffix == "beta" || suffix.starts_with("beta.");
}

bool updates(std::string_view version) { return version.find('-') == std::string_view::npos || isBeta(version); }

Choice choose(const std::vector<Release>& releases, const std::string& installed, bool beta, const std::string& declined) {
    const Release* stable = nullptr;
    const Release* test = nullptr;
    for (const auto& r : releases) {
        if (r.prerelease && !isBeta(r.tag)) continue;
        const Release*& slot = r.prerelease ? test : stable;
        if (isNewer(r.tag, installed) && (!slot || isNewer(r.tag, slot->tag))) slot = &r;
    }
    if (beta && test && (!stable || isNewer(test->tag, stable->tag))) return {Pick::update, *test};
    if (stable) return {Pick::update, *stable};
    if (!beta && test && test->version != declined) return {Pick::offer, *test};
    return {};
}

}
