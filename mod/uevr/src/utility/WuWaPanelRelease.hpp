#pragma once

#include <cstddef>
#include <cstdint>

// Stereo screen and mono theatre: when a panel's picture is handed to the headset runtime.
//
// SteamVR can show a panel image before our copy into it has run on the GPU (VR_WuWaScreenWait), so a picture is
// handed over only once it is finished. The copy runs after the whole game frame, so waiting for it in the same frame
// leaves the GPU with nothing queued until the game sends its next frame: 5 to 10 ms a picture on the simulator,
// 10 to 14% of the frame rate. Keeping the picture back until the next frame gives the same guarantee while the next
// frame is already queued. It costs one picture of delay, on the panel only: head movement is the runtime's.
namespace wuwa_panel_release {
enum class When {
    AtOnce,    // no guarantee, as UEVR does
    AfterWait, // finish the GPU work, then hand it over in this frame
    NextFrame, // hand it over at the start of the next frame; until then the previous picture shows
};

struct Now {
    bool screen;       // stereo screen or mono theatre
    bool alternate;    // alternate-eye rendering: the two panels come from different frames
    bool wait_on;      // VR_WuWaScreenWait
    bool next_on;      // VR_WuWaScreenNextFrame
    bool all_shown;    // every panel already has a finished picture of this view with the runtime
    uint64_t age_ms;   // since that picture was drawn
    bool settling;     // just after a switch of view (WuWaViewCurtain.hpp): the images still hold the old view
    size_t images;     // the runtime made this many for each panel (the smaller number)
};

// After a pause (loading, headset off) the picture kept by the runtime is too old to show again.
constexpr uint64_t oldest_ms = 250;
// One on show, one kept back, one to draw in. With two, the wait for a free image would be for the one on show, which
// is only freed by the frame that is waiting.
constexpr size_t fewest_images = 3;

constexpr When when(const Now& now) {
    if (!now.wait_on || !(now.screen || now.settling)) return When::AtOnce;
    // Both panels keep back together or not at all, so the eyes never show two different frames.
    if (now.next_on && now.images >= fewest_images && !now.settling && !now.alternate && now.all_shown && now.age_ms <= oldest_ms) return When::NextFrame;
    return When::AfterWait;
}

// An image whose wait or hand-over failed is still ours, and nothing gave it back: the next frames took another and
// another until the runtime refused, and the screen stayed black (full VR: frozen) until a switch of view. So first
// give back what is ours. An image the runtime made ready only needs handing over; one whose wait failed has to be
// waited for first. False: it will not take them now, and taking another would only add to them.
enum class Answer { done, not_ours, failed }; // not_ours: "wrong order of calls"

// While the runtime keeps refusing, making the swapchains again gives every image back. That stops the picture for a
// moment, so it takes ten refused frames in a row, and when it did not help it is not tried again for ten seconds.
constexpr uint32_t refused_frames = 10;
constexpr uint64_t remake_every_ms = 10'000;
constexpr bool make_again(uint32_t& refused, uint64_t now_ms, uint64_t& last_ms) {
    if (refused < refused_frames) ++refused;
    if (refused < refused_frames || (last_ms != 0 && now_ms - last_ms < remake_every_ms)) return false;
    refused = 0;
    last_ms = now_ms;
    return true;
}

// Swapchains that could not be made are not made again by anything else until a view switch or a new resolution, and
// without the one for the world the headset gets no picture at all. How long to wait before the next try; 0: none is
// needed. A missing depth or helper image is not a reason: each try costs a moment of picture.
constexpr uint64_t retry_after_ms(bool world_made, bool panels_made) {
    return !world_made ? 1'000 : !panels_made ? 10'000 : 0;
}

// The depth picture for the runtime takes several hundred MB in full VR, so it exists only while its option
// (VR_PassDepthToRuntime, off by default) is on. Whether to make the swapchains again because the option was turned on
// since: once each time, because making them stops the picture for a moment and a full graphics card would refuse again.
constexpr bool make_depth(bool wanted, bool made, bool& asked) {
    if (!wanted) asked = false;
    if (!wanted || made || asked) return false;
    return asked = true;
}

template <class Release, class Wait> bool give_back(uint32_t& ours, Release&& release, Wait&& wait) {
    for (; ours > 0; --ours) {
        if (release() == Answer::done) continue;
        const auto waited = wait();
        const auto released = release();
        if (released == Answer::done) continue;
        if (waited != Answer::not_ours || released != Answer::not_ours) return false;
        ours = 0; // the runtime holds nothing of ours: the count was wrong
        return true;
    }
    return true;
}
}
