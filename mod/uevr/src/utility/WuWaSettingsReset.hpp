#pragma once

// "Reset to Default Settings" in UEVR's classic window put every setting back with one click: no question, no way back,
// and the spare copy (config.txt.bak) was gone after the next change. Now the settings it replaces are kept beside
// config.txt as config-before-reset-<date>-<time>.txt, the newest five, and the window offers the newest one.
// Bringing it back keeps the settings it replaces in the same way, so either step can be taken back.
#include "WuWaSettingsFile.hpp"

#include <algorithm>
#include <cstddef>
#include <ctime>
#include <vector>

namespace wuwa_settings_reset {
namespace fs = std::filesystem;
using wuwa_settings_file::Values;

inline constexpr std::size_t copies_kept = 5;
inline constexpr std::wstring_view prefix = L"config-before-reset-", ending = L".txt";

struct Copy {
    fs::path path;
    std::string when; // "2026-12-28 15:30", with seconds when two are from the same minute
};

// Newest first.
inline std::vector<Copy> copies(const fs::path& folder) {
    std::vector<Copy> found;
    std::error_code error;
    for (fs::directory_iterator it{folder, error}, end; !error && it != end; it.increment(error)) {
        const auto name = it->path().filename().wstring();
        if (name.size() < prefix.size() + 15 + ending.size() || !name.starts_with(prefix) || !name.ends_with(ending)) continue;
        std::string stamp; // 20261228-153012
        for (const wchar_t c : name.substr(prefix.size(), 15)) stamp += c < 128 ? static_cast<char>(c) : '?';
        bool date = stamp[8] == '-';
        for (std::size_t i = 0; i < stamp.size(); ++i) date = date && (i == 8 || (stamp[i] >= '0' && stamp[i] <= '9'));
        if (!date) continue;
        found.push_back({it->path(), stamp.substr(0, 4) + '-' + stamp.substr(4, 2) + '-' + stamp.substr(6, 2) + ' ' +
            stamp.substr(9, 2) + ':' + stamp.substr(11, 2)});
    }
    std::sort(found.begin(), found.end(), [](const Copy& a, const Copy& b) { return a.path.filename() > b.path.filename(); });
    std::vector<std::string> minutes;
    for (const auto& copy : found) minutes.push_back(copy.when);
    for (std::size_t i = 0; i < found.size(); ++i) {
        if (std::count(minutes.begin(), minutes.end(), minutes[i]) > 1) {
            const auto name = found[i].path.filename().wstring();
            found[i].when += {':', static_cast<char>(name[prefix.size() + 13]), static_cast<char>(name[prefix.size() + 14])};
        }
    }
    return found;
}

// False: no copy was written, so nothing may be replaced.
inline bool keep(const fs::path& folder, const Values& now, const std::tm& time) {
    if (now.empty()) return false;
    wchar_t stamp[32]{};
    if (!std::wcsftime(stamp, std::size(stamp), L"%Y%m%d-%H%M%S", &time)) return false;
    const auto before = copies(folder);
    auto path = folder / (std::wstring{prefix} + stamp + std::wstring{ending});
    std::error_code error;
    for (int i = 2; fs::exists(path, error); ++i) // twice in one second
        path = folder / (std::wstring{prefix} + stamp + L"-" + std::to_wstring(i) + std::wstring{ending});
    if (!wuwa_settings_file::replace(path, now)) return false;
    // Going back and forth must not push the other copies out: the same settings are kept once.
    std::size_t kept = 1;
    for (const auto& copy : before) {
        const bool same = wuwa_settings_file::load(copy.path, wuwa_settings_file::Backup::ignore).values == now;
        if (same || ++kept > copies_kept) fs::remove(copy.path, error);
    }
    return true;
}
} // namespace wuwa_settings_reset
