#pragma once
// When to turn the game's mirrors back on at the character screen, and what to log (WuWaMirrorSwitch.hpp). Pure, for
// dev/test_mirror_switch.cpp.
#include <cstdint>
#include <optional>

namespace wuwa_mirror_switch {
constexpr uint64_t closed_every_ms = 1'000, open_every_ms = 250, window_ms = 1'000;
constexpr uint32_t most_writes = 20; // a visit: a game that turns it off again every frame wins

// Unreal's console variable flags: options in the low 16 bits, the priority of the last change (0 to 9) in the top byte.
constexpr bool plausible_flags(uint32_t flags) { return (flags & 0x00ff0000) == 0 && (flags >> 24) <= 9; }

struct Sample {
    bool open{};                  // the character screen shows (its showroom is around the camera)
    std::optional<float> value{}; // r.Kuro.EnablePlanarReflection; above 0 the game draws mirrors
    uint64_t built{}, drawn{};    // running counts: mirror pictures set up, and drawn
};
struct Report { bool on{}, built{}, drawn{}; bool operator==(const Report&) const = default; };
struct Step {
    bool turn_on{};
    std::optional<Report> report{}; // something changed since the last line of this visit
};

class Keeper {
public:
    uint64_t interval() const { return open_ ? open_every_ms : closed_every_ms; }

    Step step(uint64_t now, const Sample& s) {
        Step out;
        if (!s.value) return out;
        const bool on = *s.value > 0.f;
        if (!s.open) {
            open_ = false;
            was_on_ = on; // a player who has mirrors off in the game keeps them off
            return out;
        }
        if (!open_) {
            open_ = true;
            writes_ = 0;
            window_start_ = now;
            built_ = s.built;
            drawn_ = s.drawn;
            last_.reset();
        }
        // The game turned them off while the screen is open. Nothing to put back later: they were on before it.
        if (!on && was_on_.value_or(false) && writes_ < most_writes) {
            ++writes_;
            out.turn_on = true;
        }
        if (now - window_start_ >= window_ms) {
            const Report report{on, s.built != built_, s.drawn != drawn_};
            window_start_ = now;
            built_ = s.built;
            drawn_ = s.drawn;
            if (last_ != report) out.report = last_ = report;
        }
        return out;
    }
    uint32_t writes() const { return writes_; }

private:
    bool open_{};
    std::optional<bool> was_on_{};
    uint32_t writes_{};
    uint64_t window_start_{}, built_{}, drawn_{};
    std::optional<Report> last_{};
};
} // namespace wuwa_mirror_switch
