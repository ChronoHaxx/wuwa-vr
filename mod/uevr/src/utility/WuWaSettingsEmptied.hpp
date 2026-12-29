#pragma once

// Apart from WuWaSettingsFile.hpp because every mod's settings use it: a change there compiles six files, not sixty.
#include <set>
#include <string>

namespace wuwa_settings_file {
// Text settings that are empty right now. An empty value is not written, so without this the old one would be kept.
inline std::set<std::string>& emptied() {
    thread_local std::set<std::string> names;
    return names;
}
} // namespace wuwa_settings_file
