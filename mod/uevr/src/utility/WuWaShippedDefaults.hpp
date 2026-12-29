#pragma once
#include <charconv>
#include <cmath>
#include <map>
#include <string>
#include <string_view>
#include <type_traits>

// The settings a package comes with (wuwa-profile-defaults.txt beside config.txt, written by the launcher). A new player
// starts from these, not from the defaults in the code, which differ in ten places: HUD size, distance and height, the
// first-person motion... So this is what "Default" means in the VR menu, what X goes back to, and what the dot compares
// with. Without the file, or for a setting it does not hold, the code's default counts.
namespace wuwa_shipped {
using Values = std::map<std::string, std::string, std::less<>>;

template <typename T>
T value(const Values& values, std::string_view key, T otherwise) {
    const auto it = values.find(key);
    if (it == values.end()) return otherwise;
    const std::string_view text{it->second};
    if constexpr (std::is_same_v<T, bool>) {
        return text == "true" ? true : text == "false" ? false : otherwise;
    } else {
        T number{};
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
        if (error != std::errc{} || end != text.data() + text.size()) return otherwise;
        if constexpr (std::is_floating_point_v<T>) {
            if (!std::isfinite(number)) return otherwise;
        }
        return number;
    }
}
}
