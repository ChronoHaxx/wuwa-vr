#pragma once

// The player's settings files (config.txt, cameras.txt, cvars_*.txt): "key=value" lines.
//
// UEVR emptied the file and then wrote it line by line, so a game that died in between left a cut-off file, and the
// next start saved defaults over the rest. It also wrote only the settings this version knows, so going back one
// version, or one start without the headset's runtime, dropped the others. It opened the file through an ANSI path,
// which fails under a Windows user name with other letters. Here:
//  - a save writes a new file and swaps it in, in one step; the version before the last change stays as <name>.bak
//  - settings in the file that this version does not know are kept
//  - a file that cannot be read is never saved over
//  - config.txt and cameras.txt without any setting in them are read from their .bak (an empty cvars file is normal)
//  - a deleted file stays deleted: that is how players reset their settings
//  - the menu's saves are written by a thread of their own: a virus scanner can hold the new file for 200 ms, and the
//    headset picture must not wait for it
#include <Windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

#include "WuWaSettingsEmptied.hpp"

namespace wuwa_settings_file {
using Values = std::map<std::string, std::string>;
enum class State { ok, missing, blank, unreadable };

struct Loaded {
    Values values;
    State state{State::missing};
    bool from_backup{};
};

inline std::filesystem::path with(std::filesystem::path path, const wchar_t* ending) { return path += ending; }

inline State read_one(const std::filesystem::path& path, Values& out, int tries = 10) {
    std::error_code error;
    const bool there = std::filesystem::exists(path, error);
    if (error) return State::unreadable;
    if (!there) return State::missing;
    std::ifstream file;
    for (int i = 0; i < tries; ++i) { // another program may hold it for a moment
        file.open(path);
        if (file.is_open()) break;
        file.clear();
        Sleep(20);
    }
    if (!file.is_open()) return State::unreadable;
    bool first = true;
    for (std::string line; std::getline(file, line); first = false) {
        if (first && line.rfind("\xEF\xBB\xBF", 0) == 0) line.erase(0, 3);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto at = line.find('=');
        if (at != std::string::npos && at > 0 && at + 1 < line.size()) out[line.substr(0, at)] = line.substr(at + 1);
    }
    if (file.bad()) {
        out.clear();
        return State::unreadable;
    }
    return out.empty() ? State::blank : State::ok;
}

enum class Backup { ignore, use };

inline Loaded load(const std::filesystem::path& path, Backup backup, int tries = 10) {
    Loaded result;
    result.state = read_one(path, result.values, tries);
    if (backup == Backup::use && result.state == State::blank && read_one(with(path, L".bak"), result.values, tries) == State::ok) {
        result.state = State::ok;
        result.from_backup = true;
    }
    return result;
}

// The whole text, on the disk before it returns: after a power cut a swapped-in file must not be zeros.
inline bool write_through(const std::filesystem::path& path, const std::string& text) {
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written{};
    const bool ok = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size() &&
        FlushFileBuffers(file);
    return CloseHandle(file) && ok;
}

// Swaps in a file with exactly these values. False: the old file is still there, untouched.
// Not ReplaceFileW: that renames twice, and a game killed in between left no config.txt at all (14 of 214 tries).
inline bool replace(const std::filesystem::path& path, const Values& values, int tries = 10) {
    Values old;
    const bool had = read_one(path, old, 1) == State::ok;
    if (had && old == values) return true; // nothing changed: the backup stays the version before the last change
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY)) return false; // the player's wish
    const auto temporary = with(path, L".new");
    std::string text;
    for (const auto& [key, value] : values) text += key + '=' + value + "\r\n";
    bool done = write_through(temporary, text);
    if (done) {
        // Only a file with settings in it becomes the backup, and a copy: the file itself is there at every moment.
        if (had) {
            const auto kept = with(path, L".bak");
            SetFileAttributesW(kept.c_str(), FILE_ATTRIBUTE_NORMAL); // a read-only one would never be renewed
            CopyFileW(path.c_str(), kept.c_str(), FALSE);
        }
        done = false;
        for (int i = 0; i < tries && !done; ++i) { // another program may be reading it for a moment
            if (i) Sleep(20);
            done = MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
            if (!done && GetLastError() != ERROR_SHARING_VIOLATION && GetLastError() != ERROR_ACCESS_DENIED) break;
        }
    }
    if (!done) DeleteFileW(temporary.c_str());
    return done;
}

// Saves this version's values over the file's, keeping settings this version does not know.
inline bool save(const std::filesystem::path& path, const Values& mine, Backup backup, const std::set<std::string>& gone = {}, int tries = 10) {
    auto now = load(path, backup);
    if (now.state == State::unreadable) return false;
    for (const auto& name : gone) now.values.erase(name);
    for (const auto& [key, value] : mine) now.values[key] = value;
    return replace(path, now.values, tries);
}

// Saves in the background. A save for a file that still has one waiting is added to it, newest values first: the
// file ends up as if both had been written. done(saved) runs on that thread, once, for the newest.
struct Job {
    Values mine;
    Backup backup{};
    std::set<std::string> gone;
    std::function<void(bool)> done;
};
struct Writer {
    std::mutex mutex;
    std::condition_variable idle;
    std::map<std::filesystem::path, Job> waiting;
    bool running{};
};
// Never destroyed: the thread may outlive the statics when the game closes.
inline Writer& writer() {
    static auto* const instance = new Writer;
    return *instance;
}
inline void write_waiting() {
    auto& w = writer();
    std::unique_lock lock{w.mutex};
    while (!w.waiting.empty()) {
        auto next = w.waiting.extract(w.waiting.begin());
        lock.unlock();
        bool saved = false;
        try {
            const auto& job = next.mapped();
            saved = save(next.key(), job.mine, job.backup, job.gone, 50);
        } catch (...) {}
        try {
            if (next.mapped().done) next.mapped().done(saved);
        } catch (...) {}
        lock.lock();
    }
    w.running = false;
    w.idle.notify_all();
}
inline void save_later(const std::filesystem::path& path, Values mine, Backup backup, std::set<std::string> gone = {},
    std::function<void(bool)> done = {}) {
    auto& w = writer();
    std::scoped_lock lock{w.mutex};
    if (auto it = w.waiting.find(path); it != w.waiting.end()) {
        auto& before = it->second;
        for (const auto& name : gone) before.mine.erase(name);
        mine.merge(before.mine); // keeps the new value where both have one
        gone.merge(before.gone);
    }
    w.waiting.insert_or_assign(path, Job{std::move(mine), backup, std::move(gone), std::move(done)});
    if (std::exchange(w.running, true)) return;
    try {
        std::thread{write_waiting}.detach();
    } catch (...) {
        w.running = false; // the next save tries again
    }
}
// Before reading a file back or deleting it: waits until nothing is being written. False if that takes longer than
// this (another program holds the file): then the file is older than what is in memory, and must not be read back.
inline bool finish(std::chrono::milliseconds longest = std::chrono::seconds{4}) {
    auto& w = writer();
    std::unique_lock lock{w.mutex};
    return w.idle.wait_for(lock, longest, [&] { return !w.running; });
}

// Did the last read work? If not, the values in memory are defaults and must not be saved.
inline std::atomic<bool> config_read{true}, cameras_read{true};

template <class Config> Config open(const std::filesystem::path& path, Backup backup, int tries = 10) {
    Config config{};
    for (const auto& [key, value] : load(path, backup, tries).values) config.set(key, value);
    return config;
}
} // namespace wuwa_settings_file
