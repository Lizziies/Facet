#pragma once

#include <json.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <type_traits>

namespace config {

void load();
void save();
// saves at most once a second, after something changed
void tick();
void touch();

nlohmann::json& module(const std::string& name);
nlohmann::json& root();

// json::value throws on a type mismatch, and a hand-edited config.json must not take the game down
template <class T>
T read(const nlohmann::json& obj, const char* key, T fallback) {
    if (!obj.is_object()) return fallback;
    auto it = obj.find(key);
    if (it == obj.end()) return fallback;
    if constexpr (std::is_same_v<T, bool>) {
        return it->is_boolean() ? it->template get<bool>() : fallback;
    } else if constexpr (std::is_arithmetic_v<T>) {
        if (!it->is_number()) return fallback;
        double v = it->template get<double>();
        if (!std::isfinite(v)) return fallback;
        return T(std::clamp(v, double(std::numeric_limits<T>::lowest()), double(std::numeric_limits<T>::max())));
    } else {
        return it->is_string() ? it->template get<T>() : fallback;
    }
}

}
