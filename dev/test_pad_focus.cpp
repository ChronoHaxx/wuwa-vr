#include "../mod/uevr/src/utility/WuWaPadFocus.hpp"
#include <iostream>
using wuwa_pad_focus::allowed;
using wuwa_pad_focus::Now;
// window, in front, minimized, UEVR menu, headset shows the game
static_assert(allowed(Now{true, true, false, false, true}), "ordinary VR play");
static_assert(allowed(Now{true, true, false, false, false}), "flat play with the game in front, as before");
static_assert(allowed(Now{true, false, false, false, true}), "another window in front, headset on: the freecam froze here");
static_assert(!allowed(Now{true, false, false, false, false}), "headset off and another window in front: the pad is for something else");
static_assert(!allowed(Now{true, false, true, false, true}), "a minimized game");
static_assert(!allowed(Now{true, true, false, true, true}), "the menu owns the pad while open");
static_assert(!allowed(Now{true, false, false, true, true}), "also in the background");
static_assert(!allowed(Now{false, true, false, false, true}), "no game window yet");
int main() { std::cout << "pad focus: 8 checks passed\n"; }
