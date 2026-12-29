// Shortcuts on other buttons and keys (4.0.0): one place each, swaps, damaged settings, and texts that name them.
#include "../mod/uevr/src/utility/WuWaShortcutKeys.hpp"
#include "../mod/uevr/src/utility/WuWaKeyboard.hpp"
#undef NDEBUG
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <set>
using namespace wuwa_shortcut_keys;

namespace {
template <std::size_t N> bool each_its_own(const Places<N>& v, int places) {
    std::set<int> seen;
    for (const int one : v) if (one < 0 || one >= places || !seen.insert(one).second) return false;
    return true;
}
constexpr int recenter = 0, ui = 1, mouse = 2, portal = 4, animation = 8;
}

int main() {
    const int pads = static_cast<int>(buttons.size()), letters = static_cast<int>(keys.size());
    // The shipped lists are sound, and the keyboard's is the one the keyboard code has always had.
    assert(each_its_own(standard(pad), pads) && each_its_own(standard(keyboard), letters));
    static_assert(keyboard.size() == wuwa_keyboard::action_count - 1);
    for (std::size_t i = 0; i < keyboard.size(); ++i)
        assert(wuwa_keyboard::action_for(static_cast<uint8_t>(keys[keyboard[i].standard])) == static_cast<wuwa_keyboard::Action>(i + 1));
    std::set<std::string> settings;
    for (const auto& one : pad) assert(settings.insert(one.key).second);
    for (const auto& one : keyboard) assert(settings.insert(one.key).second);
    for (const char c : std::string_view{"WASDEQ"}) assert(key_place(c) < 0);

    // Taking a button that is in use swaps the two; nothing else moves.
    {
        Swapper<9> s{standard(pad), pads};
        auto v = standard(pad);
        assert(s.settle(v) && v == standard(pad)); // the first look
        assert(!s.settle(v));
        v[recenter] = 1;
        assert(s.settle(v) && v[recenter] == 1 && v[ui] == 0 && each_its_own(v, pads));
        assert(!s.settle(v));
        // Back again, from the other one.
        v[ui] = 1;
        assert(s.settle(v) && v == standard(pad));
    }
    // Left / right through the list: every place passed goes back to its owner, only the last one swaps.
    {
        Swapper<9> s{standard(pad), pads};
        auto v = standard(pad);
        s.settle(v);
        for (int place = 1; place <= 5; ++place) { v[recenter] = place; s.settle(v); }
        auto want = standard(pad);
        want[recenter] = 5; want[5] = 0;
        assert(v == want);
        for (int place = 4; place >= 0; --place) { v[recenter] = place; s.settle(v); }
        assert(v == standard(pad));
        // Then another shortcut: what was chosen before stays.
        v[recenter] = 2; s.settle(v);
        v[ui] = 3; s.settle(v);
        assert(v[recenter] == 2 && v[mouse] == 0 && v[ui] == 3 && v[3] == 1 && each_its_own(v, pads));
    }
    // A free key just moves; the old one is free again.
    {
        Swapper<15> s{standard(keyboard), letters};
        auto v = standard(keyboard);
        s.settle(v);
        v[7] = key_place('Z');
        assert(s.settle(v) && v[7] == key_place('Z') && each_its_own(v, letters));
        for (std::size_t i = 0; i < v.size(); ++i) assert(i == 7 || v[i] == keyboard[i].standard);
    }
    // Several at once (a profile, a reset, the launcher): taken as they are when sound.
    {
        Swapper<9> s{standard(pad), pads};
        auto v = standard(pad);
        s.settle(v);
        v = {8, 7, 6, 5, 4, 3, 2, 1, 0};
        const auto kept = v;
        assert(s.settle(v) && v == kept);
        v = standard(pad);
        assert(s.settle(v) && v == standard(pad));
    }
    // Damaged: every shortcut still ends up with a place of its own, and good ones keep theirs. A place that does not
    // exist, alone, changes nothing.
    {
        Swapper<9> s{standard(pad), pads};
        Places<9> v{3, 3, 3, 99, -5, 3, 6, 7, 8};
        assert(s.settle(v) && each_its_own(v, pads) && v[0] == 3 && v[1] == 1 && v[2] == 2 && v[4] == 4 && v[5] == 5 && v[3] == 0);
        const auto before = v;
        v[portal] = 42;
        assert(!s.settle(v) && v == before);
    }
    // Turning to something else in between makes the next change a choice of its own: just those two swap.
    {
        Swapper<9> s{standard(pad), pads};
        auto v = standard(pad);
        s.settle(v, choices());
        v[recenter] = 1; s.settle(v, choices()); // B; the game UI goes to A
        end_choice();
        v[recenter] = 4; s.settle(v, choices()); // LT; the portal goes to B, the game UI stays
        assert(v[recenter] == 4 && v[portal] == 1 && v[ui] == 0 && each_its_own(v, pads));
        v[recenter] = 5; s.settle(v, choices()); // one step on, still the same choice: the portal is back
        assert(v[recenter] == 5 && v[portal] == 4 && v[ui] == 0 && each_its_own(v, pads));
    }
    // Anything at all, for a while.
    {
        std::srand(40);
        Swapper<9> p{standard(pad), pads};
        Swapper<15> k{standard(keyboard), letters};
        auto a = standard(pad);
        auto b = standard(keyboard);
        for (int i = 0; i < 200000; ++i) {
            for (int n = std::rand() % 4; n > 0; --n) a[std::rand() % 9] = std::rand() % 13 - 2;
            for (int n = std::rand() % 4; n > 0; --n) b[std::rand() % 15] = std::rand() % 36 - 3;
            p.settle(a); k.settle(b);
            assert(each_its_own(a, pads) && each_its_own(b, letters) && a == p.now() && b == k.now());
            assert(!p.settle(a) && !k.settle(b));
        }
    }
    // What shows them.
    InUse now;
    assert(for_script(now).empty() && !moved());
    std::swap(now.on_pad[recenter], now.on_pad[ui]);
    std::swap(now.on_pad[portal], now.on_pad[animation]);
    now.on_keyboard[6] = key_place('Z'); // game UI, H as shipped
    use(now);
    assert(moved() && revision() == 1 && for_script(now) == "1,0,2,3,8,5,6,7,4");
    assert(button_now(now, 0) == 1 && button_now(now, 4) == 8 && button_now(now, 6) == 6);
    assert(shortcut_on(now, 0) == ui && shortcut_on(now, 4) == animation && shortcut_on(now, 2) == mouse);
    assert(key_now(now, 'H') == 'Z' && key_now(now, 'R') == 'R' && key_now(now, 'E') == 'E');
    const auto text = [&](const char* from, const char* down = "D-pad Down") { return named(from, now, down); };
    // Without the spaces once it is done: a text that comes through twice is not changed back.
    assert(text("L3 + B  =  SHOW UI") == "L3+A  =  SHOW UI" && text("L3+A  =  SHOW UI") == "L3+A  =  SHOW UI");
    assert(text("L3 + A") == "L3+B" && text("L3 + LB, release") == "L3+LB, release" && text("L3 + LT / F7") == "L3+D-pad Down / F7");
    assert(text("L3 + Y / X, L3 + R3, L3 + Back, L3 +") == "L3 + Y / X, L3 + R3, L3 + Back, L3 +");
    assert(text("L3 + Steuerkreuz unten: an / aus", "Steuerkreuz unten") == "L3+LT: an / aus");
    assert(text("L3 + A\xE3\x81\xA7") == "L3+B\xE3\x81\xA7"); // no space after it in Japanese
    assert(text("%s + H  =  SHOW UI") == "%s+Z  =  SHOW UI" && text("%s + M") == "%s+M" && text("%s + Hold") == "%s + Hold");
    assert(text("{VR}+{1} for full VR") == "{VR}+{1} for full VR" && text("{VR}+{H}") == "{VR}+{Z}");
    std::cout << "shortcut keys: OK\n";
}
