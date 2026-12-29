// Which keys the game gets while the VR menu opens and closes.
#include "../mod/uevr/src/utility/WuWaMenuKeys.hpp"
#undef NDEBUG
#include <cassert>
#include <cstdlib>
#include <iostream>

int main() {
    wuwa_menu_keys::Filter f;
    constexpr uint8_t enter = 13, w = 'W', escape = 27;
    // Menu closed: all of it is the game's.
    assert(!f.key(true, false, enter, false) && !f.key(true, true, enter, false) && !f.key(false, false, enter, false));
    // Menu open: neither the press, its repeats nor the release.
    assert(f.key(true, false, enter, true) && f.key(true, true, enter, true) && f.key(false, false, enter, true));
    // Held since before it opened: the repeats stop, the release arrives.
    assert(!f.key(true, false, w, false) && f.key(true, true, w, true) && !f.key(false, false, w, true));
    // The key that closes the menu: still down, repeating and then released, all after the menu has gone.
    assert(f.key(true, false, escape, true) && f.key(true, true, escape, false) && f.key(false, false, escape, false));
    assert(!f.key(true, false, escape, false) && !f.key(false, false, escape, false));
    // Released elsewhere.
    assert(f.key(true, false, enter, true)); f.reset(); assert(!f.key(false, false, enter, false));
    // In any order: the game never gets a release without its press, and gets the release of every press it got.
    std::srand(40);
    bool down[256]{}, game[256]{}, open = false;
    for (int i = 0; i < 300000; ++i) {
        const auto vk = static_cast<uint8_t>(std::rand() % 6);
        if (std::rand() % 9 == 0) { open = !open; continue; }
        const bool press = down[vk] ? std::rand() % 2 : true;
        const bool kept = f.key(press, press && down[vk], vk, open);
        if (press) {
            assert(!open || kept);
            if (!down[vk]) { assert(open == kept); game[vk] = !kept; }
        } else { assert(kept == !game[vk]); game[vk] = false; }
        down[vk] = press;
    }
    std::cout << "menu keys: OK\n";
}
