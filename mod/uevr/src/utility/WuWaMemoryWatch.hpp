#pragma once

#include <cstdint>

// Graphics memory in the log. Full VR has dropped to a few frames a second some time after a switch from a screen
// (October 2026, eyes of 3292 pixels and more, never at 2688). The likely cause is a full graphics card: Windows then
// moves textures to the PC's own memory. No log held the numbers, so these lines do: five seconds after each switch of
// view, when the new pictures are made and the old ones gone, and while the game uses more than Windows gives it.
// Pure (no Windows), so dev/test_panel_release.cpp uses this file.
namespace wuwa_memory_watch {
constexpr uint64_t settle_ms = 5'000, poll_ms = 5'000, repeat_ms = 30'000;

struct Reading {
    uint64_t used{}, budget{}; // the graphics card's own memory: this game's use, and what Windows gives it
    uint64_t shared{};         // this game's graphics data in the PC's memory
};
enum class Say { nothing, after_switch, full };

struct Watch {
    uint64_t switch_due{}, next_poll{}, last_full{};

    void switched(uint64_t now) { switch_due = now + settle_ms; }
    // Whether to read the numbers in this frame.
    bool due(uint64_t now) const { return now >= next_poll || (switch_due != 0 && now >= switch_due); }
    Say judge(uint64_t now, const Reading& reading) {
        next_poll = now + poll_ms;
        if (switch_due != 0 && now >= switch_due) {
            switch_due = 0;
            return Say::after_switch;
        }
        if (reading.budget == 0 || reading.used <= reading.budget || (last_full != 0 && now - last_full < repeat_ms)) return Say::nothing;
        last_full = now;
        return Say::full;
    }
};
} // namespace wuwa_memory_watch
