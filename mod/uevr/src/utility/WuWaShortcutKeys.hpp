#pragma once

// Which button or key each shortcut has (4.0.2; owner, 29 Dec 2026: "is there a simple way to set different
// keybinds for controller and kbm"). The controller's are pressed with L3 held, the keyboard's with the VR key.
// Every shortcut always has exactly one, and no two share one: choosing one that is in use swaps the two.
//
// L3 + R3 (this menu, so nobody can lock themselves out), Y / X (a pair that is held), the double clicks and the
// LT + RT gestures (timed) stay as they are. The settings hold a place in the lists below, and so does the launcher's
// Controls page: add at the end only, never reorder. Pure logic, no ImGui or Windows (dev/test_shortcut_keys.cpp).
#include <array>
#include <atomic>
#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>

#ifndef N_
#define N_(english) english
#endif

namespace wuwa_shortcut_keys {
struct Shortcut {
    const char* key;   // its setting
    const char* label;
    const char* help;
    int standard;      // its button or key as shipped: a place in the list below
};
// Buttons, by their Xbox names.
inline constexpr std::array<const char*, 9> buttons{"A", "B", "LB", "RB", "LT", "RT", "View", "Menu", "D-pad Down"};
inline constexpr std::array<Shortcut, 9> pad{{
    {"WuWaControls_PadRecenter", N_("Recenter view"), N_("Faces the view forward from where you are now."), 0},
    {"WuWaControls_PadGameUi", N_("Show / hide game UI"), N_("Hides the game's HUD and menus for a clean view, and brings them back."), 1},
    {"WuWaControls_PadMouseMode", N_("HUD / mouse mode"), N_("Moves the HUD, or points at the game's menus like a mouse."), 2},
    {"WuWaControls_PadFixedCamera", N_("Game / fixed camera"), N_("The fixed camera stays behind you and does not swing on its own."), 3},
    {"WuWaControls_PadPortal", N_("Portal window"), N_("Shows the game in a window in front of you instead of all around."), 4},
    {"WuWaControls_PadDiorama", N_("Diorama (10\xC3\x97)"), N_("The world becomes a miniature in front of you."), 5},
    {"WuWaControls_PadFirstPerson", N_("First person"), N_("You look through your character's eyes."), 6},
    {"WuWaControls_PadPinCard", N_("Keep the controls card open"), N_("The controls card stays up without holding anything."), 7},
    {"WuWaControls_PadAnimation", N_("First person: full animation"), N_("In first person, your view moves with every step and turn of your character."), 8},
}};
// Keys, by what is printed on them. Left out: W A S D (you walk with them) and E Q (camera up / down, a pair).
inline constexpr std::string_view keys{"1234567890BCFGHIJKLMNOPRTUVXYZ"};
constexpr int key_place(char c) {
    for (std::size_t i = 0; i < keys.size(); ++i) if (keys[i] == c) return static_cast<int>(i);
    return -1;
}
// In the order of wuwa_keyboard::Action, without `none` and `count`.
inline constexpr std::array<Shortcut, 15> keyboard{{
    {"WuWaControls_KeyStereo", N_("Full VR / stereo screen"), N_("Changes between the world all around you and a big 3D screen."), key_place('1')},
    {"WuWaControls_KeyMono", N_("Mono theatre"), N_("A big flat screen, the easiest on your eyes. The same key goes back."), key_place('2')},
    {"WuWaControls_KeyPortal", pad[4].label, pad[4].help, key_place('3')},
    {"WuWaControls_KeyDiorama", pad[5].label, pad[5].help, key_place('4')},
    {"WuWaControls_KeyBlur", N_("Blur (depth of field)"), N_("The game's background blur, on or off."), key_place('B')},
    {"WuWaControls_KeyHideNear", N_("Hide characters at your eyes"), N_("Hides anyone who stands right where your eyes are."), key_place('N')},
    {"WuWaControls_KeyGameUi", pad[1].label, pad[1].help, key_place('H')},
    {"WuWaControls_KeyRecenter", pad[0].label, pad[0].help, key_place('R')},
    {"WuWaControls_KeyFirstPerson", pad[6].label, pad[6].help, key_place('F')},
    {"WuWaControls_KeyFixedCamera", pad[3].label, pad[3].help, key_place('T')},
    {"WuWaControls_KeyFreecam", N_("Freecam"), N_("Flies the camera away from your character."), key_place('C')},
    {"WuWaControls_KeyAnimation", pad[8].label, pad[8].help, key_place('G')},
    {"WuWaControls_KeyMouseMode", pad[2].label, pad[2].help, key_place('M')},
    {"WuWaControls_KeyPinCard", pad[7].label, pad[7].help, key_place('K')},
    {"WuWaControls_KeyScreenshot", N_("Screenshot"), N_("Takes a Windows screenshot of the game's window."), key_place('P')},
}};

// Above the lists in the menu.
inline constexpr const char* pad_how = N_("Hold L3 and press the button. To change one, press left / right on its row. If the button is in use, the two swap.");
inline constexpr const char* keyboard_how = N_("Hold the VR key and press the key. To change one, press the new key while its row is chosen, or left / right. If it is in use, the two swap.");

template <std::size_t N> using Places = std::array<int, N>;
template <std::size_t N> constexpr Places<N> standard(const std::array<Shortcut, N>& list) {
    Places<N> out{};
    for (std::size_t i = 0; i < N; ++i) out[i] = list[i].standard;
    return out;
}

// Keeps every shortcut on a place of its own, whoever changed the settings: this menu, UEVR's, a reset, the launcher,
// a loaded profile or a hand-edited file.
template <std::size_t N> class Swapper {
public:
    Swapper(const Places<N>& standard, int places) : m_standard{standard}, m_now{standard}, m_base{standard}, m_places{places} {}
    // values: as the settings have them now; corrected in place. True when the shortcuts are not where they were.
    // choice: a number that changes when the player turns to something else (choices() below).
    bool settle(Places<N>& values, unsigned choice = 0) {
        if (choice != m_choice) { m_choice = choice; m_moving = -1; }
        if (values == m_now && m_known) return false;
        int one = -1, changes = 0;
        for (std::size_t i = 0; i < N; ++i) if (values[i] != m_now[i]) { one = static_cast<int>(i); ++changes; }
        if (m_known && changes == 1) {
            // One shortcut moved. While it is the same one, step after step (left / right through the list), each step
            // starts from where all of them were before the first: only the last one passed swaps with it.
            if (one != m_moving) { m_base = m_now; m_moving = one; }
            int want = values[one];
            if (want < 0 || want >= m_places) want = m_now[one];
            values = m_base;
            for (std::size_t i = 0; i < N; ++i) if (static_cast<int>(i) != one && values[i] == want) values[i] = m_base[one];
            values[one] = want;
        } else {
            repair(values);
            m_base = values;
            m_moving = -1;
        }
        const bool moved = !m_known || values != m_now;
        m_known = true;
        m_now = values;
        return moved;
    }
    const Places<N>& now() const { return m_now; }

private:
    // First come, first served; the others go to their own place as shipped, or to the first free one.
    void repair(Places<N>& values) const {
        const auto taken = [&](int place) { for (const int v : values) if (v == place) return true; return false; };
        for (std::size_t i = 0; i < N; ++i) {
            bool good = values[i] >= 0 && values[i] < m_places;
            for (std::size_t j = 0; good && j < i; ++j) good = values[j] != values[i];
            if (!good) values[i] = -1;
        }
        for (std::size_t i = 0; i < N; ++i) if (values[i] < 0 && !taken(m_standard[i])) values[i] = m_standard[i];
        for (std::size_t i = 0; i < N; ++i) for (int place = 0; values[i] < 0 && place < m_places; ++place) if (!taken(place)) values[i] = place;
    }
    Places<N> m_standard, m_now, m_base;
    int m_places{}, m_moving{-1};
    unsigned m_choice{};
    bool m_known{};
};

// The shortcuts in use, for everything that shows them. Changed on the game's frame thread, read on others.
struct InUse {
    Places<9> on_pad{standard(pad)};
    Places<15> on_keyboard{standard(keyboard)};
};
namespace detail {
inline std::mutex mutex;
inline InUse in_use;
inline std::atomic<unsigned> revision{};
inline std::atomic<bool> moved{};
inline std::atomic<unsigned> choices{};
}
// Stepping a shortcut through the list is one choice, until the player leaves its row or the menu.
inline unsigned choices() { return detail::choices.load(); }
inline void end_choice() { ++detail::choices; }
inline void use(const InUse& now) {
    std::scoped_lock lock{detail::mutex};
    detail::in_use = now;
    detail::moved.store(now.on_pad != standard(pad) || now.on_keyboard != standard(keyboard));
    ++detail::revision;
}
inline InUse in_use() { std::scoped_lock lock{detail::mutex}; return detail::in_use; }
inline unsigned revision() { return detail::revision.load(); } // counts up with every change
inline bool moved() { return detail::moved.load(); }           // something is not on its shipped place

// Where the shortcut shipped on this button is now; and the shortcut that is on this button now.
inline int button_now(const InUse& now, int shipped) {
    for (std::size_t i = 0; i < pad.size(); ++i) if (pad[i].standard == shipped) return now.on_pad[i];
    return shipped;
}
inline int shortcut_on(const InUse& now, int button) {
    for (std::size_t i = 0; i < pad.size(); ++i) if (now.on_pad[i] == button) return static_cast<int>(i);
    return -1;
}
// The key a shortcut has now, by the letter or digit it shipped with. Others (E, Q, W...) are what they are.
inline char key_now(const InUse& now, char shipped) {
    const int place = key_place(shipped);
    for (std::size_t i = 0; place >= 0 && i < keyboard.size(); ++i) if (keyboard[i].standard == place) return keys[now.on_keyboard[i]];
    return shipped;
}
// For the camera script: the button of each shortcut in turn, "" while all are where they shipped.
inline std::string for_script(const InUse& now) {
    if (now.on_pad == standard(pad)) return {};
    std::string out;
    for (const int place : now.on_pad) out += (out.empty() ? "" : ",") + std::to_string(place);
    return out;
}

// A translated text names shortcuts as they shipped ("L3 + A", "%s + H", "{VR}+{1}"): the same text with the ones in
// use. down: how this language writes D-pad Down; the other buttons have one name in every language. Written "L3+B", without
// the spaces: some texts come through here twice (a status line built at run time), and must not be changed back.
inline std::string named(std::string text, const InUse& now, std::string_view down) {
    const auto word = [](unsigned char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); };
    const auto name = [&](int button) { return button == 8 ? down : std::string_view{buttons[button]}; };
    const std::string from = std::move(text);
    std::string out;
    out.reserve(from.size() + 8);
    for (std::size_t at = 0; at < from.size();) {
        const std::string_view rest = std::string_view{from}.substr(at);
        bool done = false;
        constexpr std::string_view with_l3 = "L3 + ";
        if (rest.substr(0, with_l3.size()) == with_l3) {
            const auto after = rest.substr(with_l3.size());
            int found = -1;
            for (int i = 0; i < static_cast<int>(buttons.size()); ++i) {
                const auto one = name(i);
                if (!one.empty() && after.substr(0, one.size()) == one && (after.size() == one.size() || !word(after[one.size()])) &&
                    (found < 0 || one.size() > name(found).size())) found = i;
            }
            if (found >= 0) {
                out.append("L3+").append(name(button_now(now, found)));
                at += with_l3.size() + name(found).size();
                done = true;
            }
        }
        for (const std::string_view lead : {std::string_view{"%s + "}, std::string_view{"{VR}+{"}}) {
            if (done || rest.size() <= lead.size() || rest.substr(0, lead.size()) != lead) continue;
            if (rest.size() > lead.size() + 1 && word(rest[lead.size() + 1])) continue;
            out.append(lead[0] == '%' ? std::string_view{"%s+"} : lead).push_back(key_now(now, rest[lead.size()]));
            at += lead.size() + 1;
            done = true;
        }
        if (!done) out.push_back(from[at++]);
    }
    return out;
}
}
