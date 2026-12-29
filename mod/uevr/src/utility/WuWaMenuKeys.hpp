#pragma once
// Keys pressed while the VR menu is open are the menu's: the game behind it gets neither the press nor the release. UEVR
// held them back only while the mouse was over the menu, so Enter opened the game's chat and 1 changed the character
// (seen in the game, 29 Dec 2026, choosing keys on the Keyboard shortcuts page).
#include <array>
#include <cstdint>
#include <utility>

namespace wuwa_menu_keys {
class Filter {
public:
    // True: keep this one from the game. A key held since before the menu opened stays the game's, so that its release
    // arrives there and nobody walks on; only its repeats stop.
    bool key(bool down, bool repeat, uint8_t vk, bool menu_open) {
        if (!down) return std::exchange(m_taken[vk], false);
        if (!repeat) m_taken[vk] = menu_open;
        return menu_open || m_taken[vk];
    }
    // The window lost or got the focus: releases may have gone elsewhere.
    void reset() { m_taken = {}; }

private:
    std::array<bool, 256> m_taken{};
};
}
