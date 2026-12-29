// The character screen's mirror (WuWaMirrorSwitch.hpp): when the game's switch is turned on again, and which lines the log gets.
#include <cstdio>
#include "../mod/uevr/src/utility/WuWaMirrorSwitchPolicy.hpp"
using namespace wuwa_mirror_switch;

int main() {
    int failed = 0, checks = 0;
    const auto check = [&](bool ok, const char* name) { ++checks; if (!ok) { std::printf("FAIL %s\n", name); ++failed; } };
    struct Game { // the game's variable and a mirror that is drawn only while it is on
        float value{1.f}; uint64_t built{}, drawn{}; Keeper keeper{}; uint64_t now{1'000}; int writes{}, reports{}; Report last{};
        void run(uint64_t ms, bool open, bool mine = true, bool rewrites = false) {
            for (const auto end = now + ms; now < end; now += keeper.interval()) {
                if (rewrites) value = 0;
                if (open && value > 0) { built += 40; drawn += 20; }
                const auto step = keeper.step(now, {open, value, built, drawn});
                if (step.turn_on) { ++writes; if (mine) value = 1; }
                if (step.report) { ++reports; last = *step.report; }
            }
        }
    };
    {   // The likely fault: on in the world, turned off by the game when the weapon tab opens.
        Game g; g.run(5'000, false); g.run(5'000, true);
        check(g.writes == 0 && g.reports == 1 && g.last == Report{true, true, true}, "a healthy mirror is left alone and logged once");
        g.value = 0; g.run(5'000, true);
        check(g.writes == 1 && g.value == 1.f && g.last == Report{true, true, true}, "turned on again, once");
        g.run(5'000, false);
        check(g.value == 1.f && g.writes == 1, "left as it was before the screen");
    }
    {   // Off in the game's own settings: stays off, on the screen and after it.
        Game g; g.value = 0; g.run(5'000, false); g.run(5'000, true); g.run(5'000, false);
        check(g.writes == 0 && g.value == 0.f && g.last == Report{false, false, false}, "a player's own choice is kept");
    }
    {   // The first look happens with the screen already open: nothing known, nothing changed.
        Game g; g.value = 0; g.run(5'000, true);
        check(g.writes == 0 && g.reports == 1, "no guess without a value from before");
    }
    {   // The game turns it off again every frame: bounded for this visit, tried again at the next one.
        Game g; g.run(2'000, false); g.run(60'000, true, true, true);
        check(g.writes == int(most_writes), "bounded writes in one visit");
        g.value = 1; g.run(2'000, false); g.run(3'000, true, true, true);
        check(g.writes > int(most_writes) && g.writes <= int(most_writes) + 13, "tried again at the next visit");
    }
    {   // The other cause: the switch is on and the mirror still stands still. The log must show exactly that.
        Game g; g.run(2'000, false);
        for (int i = 0; i < 40; ++i) { const auto step = g.keeper.step(g.now += 250, {true, 1.f, 7, 7}); if (step.report) { ++g.reports; g.last = *step.report; } if (step.turn_on) ++g.writes; }
        check(g.writes == 0 && g.reports == 1 && g.last == Report{true, false, false}, "on, but no new pictures");
    }
    {   // An unreadable value changes nothing.
        Keeper k; k.step(0, {false, 1.f, 0, 0}); const auto step = k.step(1'000, {true, std::nullopt, 0, 0});
        check(!step.turn_on && !step.report, "an unreadable value");
    }
    check(plausible_flags(0x08000020) && plausible_flags(0) && plausible_flags(0x09000000), "real flags");
    check(!plausible_flags(0x7ff61234) && !plausible_flags(0x0a000000) && !plausible_flags(0x02120000), "a pointer or other data is not flags");
    std::printf("mirror switch: %d of %d checks passed\n", checks - failed, checks);
    return failed ? 1 : 0;
}
