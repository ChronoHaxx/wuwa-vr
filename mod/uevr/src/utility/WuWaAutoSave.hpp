#pragma once

// When a changed setting is written to config.txt, and which values are only for a while.
//
// UEVR saves config.txt when a menu opens or closes. What a controller shortcut changed was gone after quitting, and a
// crash with the menu open took everything changed since it opened. Settings change in about ninety places (scripts,
// shortcuts, menu rows, UEVR's own windows), so none of them has to say so. Instead:
//  - Watch compares what a save would write now with what was written last, once a second. A difference that is still
//    there at the next look is saved: within about two seconds, also while a height or a slider is still moving.
//  - Temporary knows the values a feature sets for a while: the menu HUD, a step of a test plan. A save writes the
//    player's own value for those, so a crash or a quit in the middle does not make them the saved ones.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace wuwa_auto_save {
using Values = std::map<std::string, std::string>;
using Clock = std::chrono::steady_clock;

// On the thread that saves, except failed().
class Watch {
public:
    static constexpr std::chrono::seconds every{1};
    static constexpr std::chrono::seconds after_failure{30}; // a read-only or held file: not a try every second

    bool time_to_look(Clock::time_point now) {
        if (m_failed.exchange(false)) {
            m_next = now + after_failure;
            m_written.clear(); // so it still counts as unsaved
        }
        if (now < m_next) return false;
        m_next = now + every;
        return true;
    }

    // True: save now. The first look only notices the change.
    bool look(const Values& now) {
        if (!unsaved(now)) return m_noticed = false;
        return std::exchange(m_noticed, true);
    }

    // Before the first save the values in memory may be defaults, not the player's: nothing counts as unsaved.
    bool unsaved(const Values& now) const { return m_known && now != m_written; }

    void saving(Values now) {
        m_written = std::move(now);
        m_known = true;
        m_noticed = false;
    }

    void failed() { m_failed = true; } // any thread

private:
    Clock::time_point m_next{};
    Values m_written;
    bool m_known{}, m_noticed{};
    std::atomic<bool> m_failed{};
};

// Scripts set such a value as set_mod_value(temporary_key, "key=value"). Any thread.
inline constexpr const char* temporary_key = "WuWaSettings_Temporary";

class Temporary {
public:
    // Sets key for a while. The player's own value is what it had before, unless own says otherwise. A second value
    // for the same key keeps the first one's own value, unless the player changed it in between.
    template <class Get, class Set>
    void hold(const std::string& key, Get&& get, Set&& set, std::optional<std::string> own = {}) {
        std::scoped_lock lock{m_mutex};
        const std::string before = get();
        if (!own) {
            const auto held = m_held.find(key);
            own = held != m_held.end() && held->second.applied == before ? held->second.own : before;
        }
        set();
        std::string applied = get();
        if (applied == *own) m_held.erase(key);
        else m_held.insert_or_assign(key, Held{std::move(*own), std::move(applied)});
        ++m_version;
    }

    // An ordinary change of key: from here on this is the player's own value.
    template <class Set>
    void write(const std::string& key, Set&& set) {
        std::unique_lock lock{m_mutex};
        const auto held = m_held.find(key);
        if (held == m_held.end()) {
            lock.unlock();
            set();
            return;
        }
        set();
        m_held.erase(held);
        ++m_version;
    }

    // The player's own value while key has another one for a while (now: what it has at the moment); otherwise nothing.
    std::optional<std::string> own(const std::string& key, const std::string& now) {
        std::scoped_lock lock{m_mutex};
        const auto held = m_held.find(key);
        if (held == m_held.end() || held->second.applied != now) return {};
        return held->second.own;
    }
    // Something else is to be saved as the player's own value. Nothing happens if key has none for a while.
    void change_own(const std::string& key, std::string own) {
        std::scoped_lock lock{m_mutex};
        if (const auto held = m_held.find(key); held != m_held.end()) held->second.own = std::move(own);
    }

    std::uint64_t version() const { return m_version; }

    // Puts the player's own values into what is about to be saved. False: a held value changed since version() was
    // read, so the collected values may mix old and new; collect them again.
    bool put_own(Values& values, std::uint64_t version) {
        std::scoped_lock lock{m_mutex};
        for (auto it = m_held.begin(); it != m_held.end();) {
            const auto found = values.find(it->first);
            // An empty text setting is not in the list.
            if ((found == values.end() ? std::string{} : found->second) != it->second.applied) {
                if (version == m_version) it = m_held.erase(it); // the player changed it: theirs now
                else ++it;
                continue;
            }
            if (it->second.own.empty()) values.erase(it->first);
            else values[it->first] = it->second.own;
            ++it;
        }
        return version == m_version;
    }

private:
    struct Held { std::string own, applied; };
    std::mutex m_mutex;
    std::map<std::string, Held> m_held;
    std::atomic<std::uint64_t> m_version{};
};

inline Temporary& temporary() {
    static auto* const instance = new Temporary; // never destroyed: the game may still be saving while it closes
    return *instance;
}
} // namespace wuwa_auto_save
