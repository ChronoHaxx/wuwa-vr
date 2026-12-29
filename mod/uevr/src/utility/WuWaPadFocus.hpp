#pragma once
// When the controller belongs to the game (24 Dec 2026).
// WuWa keeps taking the pad after another window comes to the front, and in the headset nobody
// sees that happen. The controls script used to stop at that moment, so walking still worked while
// double R3 did nothing and a freecam switched on in the VR menu stood still. The pad shortcuts
// now also run in the background while the headset shows the game. Keys, mouse clicks and the
// screenshot shortcut act on the window in front, so they still need the game there
// (WuWaControlsComponent::game_focused).
namespace wuwa_pad_focus {
struct Now {
    bool window{};         // the game window is known
    bool in_front{};       // and is the foreground window
    bool minimized{};
    bool uevr_menu{};      // the menu owns the pad while open
    bool headset_shows{};  // the headset is worn and this game has its focus
};
inline constexpr bool allowed(const Now& n) {
    return n.window && !n.uevr_menu && (n.in_front || (n.headset_shows && !n.minimized));
}
} // namespace wuwa_pad_focus
