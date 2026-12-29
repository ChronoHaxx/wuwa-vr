#pragma once

#include <cstdint>

// Switching between full VR, the stereo screen and mono theatre (OpenXR, DirectX 12).
//
// The game needs a few frames to follow a switch. A headset recording of game 4.0 (23 Dec 2026, 10 switches) shows
// what players saw meanwhile, for 2 to 4 game frames: the world with a black 16:9 corner left over from the flat
// camera, then the right eye still without effects the left eye had, the old screen picture where the HUD and the
// controls card belong, or a stereo screen with only the HUD in the left eye. The curtain keeps all of it black
// until both eyes have had time to catch up: about a tenth of a second.
namespace wuwa_view_curtain {
constexpr uint32_t frames = 4;         // frames with this view's pictures ready, not shown
constexpr uint64_t longest_ms = 400;   // whatever is missing, never black for longer than this
constexpr uint32_t settle_frames = 8;  // frames for which the HUD and the menu image are finished before they show:
                                       // the curtain and one round of the runtime's three images

struct Curtain {
    uint32_t left{}, settling{};
    uint64_t since_ms{};

    void close(uint64_t now_ms) {
        left = frames;
        settling = settle_frames;
        since_ms = now_ms;
    }

    // Once per frame sent to the headset; ready: this view has something to show. True while it stays black.
    bool hides(bool ready, uint64_t now_ms) {
        if (settling) --settling;
        if (!left) return false;
        if (now_ms - since_ms >= longest_ms) {
            left = 0;
            return false;
        }
        if (ready) --left;
        return true;
    }
};
}
