#include "../mod/uevr/src/utility/WuWaPanelRelease.hpp"
#include "../mod/uevr/src/utility/WuWaMemoryWatch.hpp"
#include <array>
#include <iostream>
#include <optional>
using namespace wuwa_panel_release;
// screen, alternate eyes, wait on, next frame on, all shown, age, just switched, images
static_assert(when({true, false, true, true, true, 20, false, 2}) == When::AfterWait, "two images: the third step would wait for itself");
static_assert(when({true, false, true, true, true, 20, false, 0}) == When::AfterWait, "no images known");
static_assert(when({false, false, true, true, true, 0, false, 3}) == When::AtOnce, "full VR: the HUD panel is left alone");
static_assert(when({true, false, false, true, true, 0, false, 3}) == When::AtOnce, "the wait is off: nothing is kept back either");
static_assert(when({true, false, true, false, true, 0, false, 3}) == When::AfterWait, "the default");
static_assert(when({true, false, true, true, true, 20, false, 3}) == When::NextFrame, "the faster way");
static_assert(when({true, true, true, true, true, 20, false, 3}) == When::AfterWait, "alternate-eye rendering");
static_assert(when({true, false, true, true, false, 20, false, 3}) == When::AfterWait, "the first picture of a view shows at once");
static_assert(when({true, false, true, true, true, 251, false, 3}) == When::AfterWait, "after a pause the old picture is not shown again");
static_assert(when({false, false, true, true, true, 20, true, 3}) == When::AfterWait, "full VR just after a switch: finish the HUD image first");
static_assert(when({true, false, true, true, true, 20, true, 3}) == When::AfterWait, "a screen just after a switch");
static_assert(when({false, false, false, false, true, 20, true, 3}) == When::AtOnce, "the wait is off");

static_assert(retry_after_ms(true, true) == 0, "only a depth or helper image is missing: leave the picture alone");
static_assert(retry_after_ms(false, false) == 1'000 && retry_after_ms(false, true) == 1'000, "no picture at all: every second");
static_assert(retry_after_ms(true, false) == 10'000, "the world shows, the HUD or menu does not");

// The bookkeeping of D3D12Component::OpenXR, with frame numbers for pictures: begin_panels hands over what was kept
// back, then each panel draws and keeps back or hands over. Returns what the two eyes show, 0 for nothing.
struct Panel { std::optional<int> held; int shown_picture{}; bool shown{}, visible{}; };
struct Pair {
    std::array<Panel, 2> panels;
    When now{When::AtOnce};
    int last{};
    std::array<int, 2> frame(int number, int age_ms, bool next_on, bool second_fails = false) {
        bool all = true;
        for (auto& p : panels) {
            if (p.held) { p.shown_picture = *p.held; p.held.reset(); p.shown = true; }
            all = all && p.shown;
            p.visible = false;
        }
        now = when({true, false, true, next_on, all, static_cast<uint64_t>(age_ms), false, 3});
        for (int i = 0; i < 2; ++i) {
            auto& p = panels[i];
            if (i == 1 && second_fails) { p.shown_picture = -1; p.shown = false; continue; } // released without a picture
            if (now == When::NextFrame) p.held = number;
            else { p.shown_picture = number; p.shown = true; }
            p.visible = true;
        }
        const bool pair = panels[0].visible && panels[1].visible;
        return {pair ? panels[0].shown_picture : 0, pair ? panels[1].shown_picture : 0};
    }
};

int main() {
    int checks = 0, failed = 0;
    const auto expect = [&](std::array<int, 2> seen, int picture, const char* what) {
        ++checks;
        if (seen[0] != picture || seen[1] != picture) {
            ++failed;
            std::cout << "FAILED " << what << ": eyes show " << seen[0] << " and " << seen[1] << ", expected " << picture << "\n";
        }
    };
    Pair p;
    expect(p.frame(1, 0, true), 1, "first picture shows at once");
    expect(p.frame(2, 20, true), 1, "then one picture behind");
    expect(p.frame(3, 20, true), 2, "and steady");
    expect(p.frame(4, 20, false), 4, "switched off: current again, nothing left behind");
    expect(p.frame(5, 20, true), 4, "switched on: the last finished picture");
    expect(p.frame(6, 20, true, true), 0, "one eye failed: hide both");
    expect(p.frame(7, 20, true), 7, "both eyes start again together");
    expect(p.frame(8, 20, true), 7, "and settle one behind");
    expect(p.frame(9, 900, true), 9, "after a pause the current picture");
    // Never an older picture after a newer one, whatever is switched and when: the fault this exists for.
    Pair q;
    int previous = 0;
    unsigned random = 7;
    for (int i = 1; i <= 5000; ++i) {
        random = random * 1103515245u + 12345u;
        const auto seen = q.frame(i, (random >> 16) % 40 == 0 ? 400 : 20, (random >> 18) % 5 != 0, (random >> 21) % 50 == 0);
        ++checks;
        if (seen[0] != seen[1] || (seen[0] && (seen[0] < previous || seen[0] < i - 1))) { ++failed; std::cout << "FAILED at frame " << i << "\n"; break; }
        if (seen[0]) previous = seen[0];
    }
    // A runtime that keeps to OpenXR's order of calls and fails now and then. After any run of failures the screen gets
    // its image back, and it never holds more than it should.
    struct Runtime {
        int acquired{}, ready{}, broken{}; // ready: waited for, so it may be handed over
        Answer wait() {
            if (broken > 0) { --broken; return Answer::failed; }
            if (acquired == ready) return Answer::not_ours;
            ++ready;
            return Answer::done;
        }
        Answer release() {
            if (ready == 0) return Answer::not_ours;
            if (broken > 0) { --broken; return Answer::failed; }
            --ready; --acquired;
            return Answer::done;
        }
    };
    for (int waited = 0; waited < 2; ++waited) for (int count = 0; count <= 3; ++count) for (int broken = 0; broken <= 8; ++broken) {
        Runtime runtime{count, waited ? count : 0, broken};
        uint32_t ours = static_cast<uint32_t>(count);
        int frames = 0;
        while (!give_back(ours, [&] { return runtime.release(); }, [&] { return runtime.wait(); }) && frames < 20) ++frames;
        ++checks;
        if (ours != 0 || runtime.acquired != 0 || runtime.ready != 0 || frames > broken) {
            ++failed;
            std::cout << "FAILED give back " << count << (waited ? " ready" : " not ready") << ", " << broken << " failures: " << ours << " left after " << frames << " frames\n";
        }
    }
    // The count is wrong and the runtime holds nothing: carry on, not stuck for ever.
    Runtime empty;
    uint32_t ours = 2;
    checks += 2;
    if (!give_back(ours, [&] { return empty.release(); }, [&] { return empty.wait(); }) || ours != 0) { ++failed; std::cout << "FAILED a wrong count\n"; }
    // A dead runtime: says so, and keeps the count.
    ours = 1;
    if (give_back(ours, [] { return Answer::failed; }, [] { return Answer::failed; }) || ours != 1) { ++failed; std::cout << "FAILED a dead runtime\n"; }
    // A runtime that refuses for a minute at 90 frames a second: made again after ten frames, then every ten seconds.
    uint32_t refused = 0;
    uint64_t last = 0;
    int remade = 0, first = 0;
    for (int frame = 1; frame <= 90 * 60; ++frame) {
        if (make_again(refused, 5'000'000 + frame * 1000 / 90, last) && ++remade == 1) first = frame;
    }
    checks += 3;
    if (first != 10 || remade != 6) { ++failed; std::cout << "FAILED made again " << remade << " times, first after " << first << " frames\n"; }
    // Two panels refusing in the same frame: one remake serves both.
    uint32_t left = 9, right = 9;
    last = 0;
    if (!make_again(left, 1000, last) || make_again(right, 1000, last)) { ++failed; std::cout << "FAILED two panels, two remakes\n"; }
    // One bad frame now and then is no reason: a frame that works sets the count back to 0.
    refused = 0; last = 0;
    for (int frame = 0; frame < 9; ++frame) if (make_again(refused, 1000 + frame, last)) { ++failed; std::cout << "FAILED too early\n"; }
    // The depth picture: made only while its option is on, asked for once when that is turned on, and not in every frame
    // when the runtime cannot make it.
    bool asked = false;
    checks += 4;
    if (make_depth(false, false, asked) || make_depth(true, true, asked)) { ++failed; std::cout << "FAILED depth made for nothing\n"; }
    if (!make_depth(true, false, asked)) { ++failed; std::cout << "FAILED depth not asked for\n"; }
    for (int frame = 0; frame < 90 * 60; ++frame) if (make_depth(true, false, asked)) { ++failed; std::cout << "FAILED a card that refuses is asked again\n"; break; }
    if (make_depth(false, false, asked) || !make_depth(true, false, asked)) { ++failed; std::cout << "FAILED depth turned on a second time\n"; }
    // Graphics memory in the log: once, five seconds after a switch, and twice a minute at most while the card is full.
    {
        using namespace wuwa_memory_watch;
        Watch watch;
        const Reading fits{8'000, 10'000, 300}, over{10'500, 10'000, 2'000}, unknown{500, 0, 0};
        int after_switch = 0, full = 0, reads = 0;
        const auto run = [&](uint64_t from, uint64_t to, const Reading& reading) {
            for (uint64_t now = from; now < to; now += 11) {
                if (!watch.due(now)) continue;
                ++reads;
                const auto say = watch.judge(now, reading);
                after_switch += say == Say::after_switch;
                full += say == Say::full;
            }
        };
        checks += 5;
        run(1'000, 61'000, fits);
        if (after_switch != 0 || full != 0 || reads > 13) { ++failed; std::cout << "FAILED a quiet minute: " << reads << " reads\n"; }
        watch.switched(61'000);
        run(61'000, 65'900, fits);
        if (after_switch != 0) { ++failed; std::cout << "FAILED before the new pictures are there\n"; }
        run(65'900, 121'000, fits);
        if (after_switch != 1 || full != 0) { ++failed; std::cout << "FAILED " << after_switch << " lines for one switch\n"; }
        run(121'000, 181'000, over);
        if (full != 2) { ++failed; std::cout << "FAILED " << full << " lines for a full minute\n"; }
        run(181'000, 241'000, unknown);
        if (full != 2) { ++failed; std::cout << "FAILED an unknown budget counts as full\n"; }
    }
    std::cout << "panel release: " << checks - failed << " of " << checks << " checks passed\n";
    return failed ? 1 : 0;
}
