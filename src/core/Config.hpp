#pragma once

#include <json.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <type_traits>

namespace config {

void load();
// config.json was there when Facet loaded, so this is not the first start
bool existed();
void save();
// saves at most once a second, after something changed
void tick();
void touch();
void flushSnapshot(bool force = false);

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
    } else if constexpr (std::is_integral_v<T>) {
        if (it->is_number_integer()) {
            if constexpr (std::is_signed_v<T>) {
                int64_t v = it->template get<int64_t>();
                return T(std::clamp<int64_t>(v, std::numeric_limits<T>::lowest(), std::numeric_limits<T>::max()));
            } else {
                if (it->is_number_unsigned()) {
                    uint64_t v = it->template get<uint64_t>();
                    return T(std::min<uint64_t>(v, std::numeric_limits<T>::max()));
                }
                int64_t v = it->template get<int64_t>();
                return v < 0 ? T(0) : T(std::min<uint64_t>(uint64_t(v), std::numeric_limits<T>::max()));
            }
        }
        if (!it->is_number()) return fallback;
        double v = it->template get<double>();
        if (!std::isfinite(v)) return fallback;
        double lo = double(std::numeric_limits<T>::lowest());
        double hi = double(std::numeric_limits<T>::max());
        if (v <= lo) return std::numeric_limits<T>::lowest();
        if (v >= hi) return std::numeric_limits<T>::max();
        return T(v);
    } else if constexpr (std::is_floating_point_v<T>) {
        if (!it->is_number()) return fallback;
        double v = it->template get<double>();
        if (!std::isfinite(v)) return fallback;
        return T(std::clamp(v, double(std::numeric_limits<T>::lowest()), double(std::numeric_limits<T>::max())));
    } else {
        return it->is_string() ? it->template get<T>() : fallback;
    }
}

}
