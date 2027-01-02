#pragma once
// Three engine choices that spoil the picture in VR (23 and 31 Dec 2026, game 4.0).
//
// 1. Detail distance. Unreal picks a model's detail level from its size on the screen, which is
//    max(P00, P11) / 2 * radius / distance. A VR eye covers more degrees than the flat 16:9 view, so
//    every model counts as smaller and drops to a simpler version closer to you: about 2.3 times
//    closer on the simulator (P11 1.00 against 2.32 flat). r.StaticMeshLODDistanceScale multiplies
//    that distance, so the game's own value times the ratio of the two puts the switch back where
//    the flat game has it.
// 2. Hidden-object check. The game runs with r.HZBOcclusion 0 (UEVR forces the same), which tests
//    each object's box against the full depth buffer. A box that lies flush with a wall fails that test on and off, and the object
//    blinks (the 4.0 hotel's lit windows). Method 1 tests against a coarser, more careful depth
//    and keeps them. It needs a separate history for each eye, so only with Native Stereo Fix.
// 3. Shadow layer centres. With r.Shadow.EnableCSMStable 1 the sun keeps one centre per shadow layer and moves it only
//    when it is off by more than 6 % of the layer's radius (0x558f2e0, light +0x2c8, keyed by layer, not by eye). The
//    other eye looks a little to the side, so a strip at its edge lies outside the layer and has no shadow there: large
//    shadows missing in one eye. With 0 each eye's layer is centred on what that eye sees.
//
// Game-thread policy, independent of the SDK (dev/test_view_detail.cpp). IO resolves the variable
// again for every read and write. Same ownership rules as WuWaTerrainLodPolicy.hpp.
#include <algorithm>
#include <cmath>
#include <cwchar>
#include "WuWaRimSuppressionPolicy.hpp"

namespace wuwa_view_detail {
using Sample = wuwa_rim::Sample;
// The flat game's exploration view: 75 degrees across a 16:9 picture.
inline constexpr float flat_fov_degrees = 75.f;
inline constexpr float flat_aspect = 16.f / 9.f;
// A headset or a broken projection must not ask for unlimited detail.
inline constexpr float min_ratio = 0.25f;
inline constexpr uint32_t readopt_limit = 5;
inline constexpr uint64_t readopt_window_ms = 60000;

inline float flat_size() { return flat_aspect / std::tan(flat_fov_degrees * 0.5f * 3.14159265f / 180.f); }
// How large the eye shows things against the flat game; nullopt until the projection is usable.
inline std::optional<float> size_ratio(float p00, float p11) {
    const float size = (std::max)(std::abs(p00), std::abs(p11));
    if (!std::isfinite(p00) || !std::isfinite(p11) || size < 0.05f || size > 20.f) return std::nullopt;
    return std::clamp(size / flat_size(), min_ratio, 1.f);
}

enum class Code { Off, Waiting, TestActive, Applied, AlreadySet, Restored, LeftChanged,
    Unavailable, ApplyFailed, RestoreFailed, PointerChanged, GameKeepsChanging };
struct Status {
    bool requested{}, eligible{}, owned{}, blocked{};
    Code code{Code::Off};
    std::optional<Sample> original;
    float target{};
    uint32_t readopts{};
};
// Log and diagnostic text, English only.
inline const char* message(Code code) {
    switch (code) {
    case Code::Off: return "off; the game's setting is untouched";
    case Code::Waiting: return "waiting for a supported VR view";
    case Code::TestActive: return "waiting for the current graphics comparison to end";
    case Code::Applied: return "applied; the game's value is kept for later";
    case Code::AlreadySet: return "already at the wanted value; nothing was written";
    case Code::Restored: return "the game's setting was restored and verified";
    case Code::LeftChanged: return "something else changed the setting; it was left as it is";
    case Code::Unavailable: return "the variable is unavailable; toggle off, then on to retry";
    case Code::ApplyFailed: return "the setting did not change; toggle off, then on to retry";
    case Code::RestoreFailed: return "the game's setting was not restored; its value is kept; toggle off, then on to retry";
    case Code::PointerChanged: return "the variable changed; no old pointer was used; toggle off, then on to retry";
    case Code::GameKeepsChanging: return "the game keeps changing the setting, so it is left to the game; toggle off, then on to retry";
    }
    return "off; the game's setting is untouched";
}

class Policy {
public:
    const Status& status() const { return s; }
    // want(game value) gives the value to hold, or nullopt while it cannot be worked out yet.
    template<class IO, class Want> void tick(bool wanted, bool eligible, bool conflict, uint64_t now_ms, IO& io, Want&& want) {
        const bool rising = wanted && !s.requested;
        s.requested = wanted; s.eligible = eligible;
        if (rising) { s.blocked = false; window_count = 0; }
        if (s.blocked) return; // A failed restore keeps owned and original for the retry.
        if (s.owned) {
            if (!wanted || !eligible) { restore(io); return; }
            const auto current = io.read();
            if (!valid(current)) { block(Code::Unavailable); return; }
            if (current->identity != s.original->identity) { abandon(Code::PointerChanged); return; }
            if (close_to(current->value, s.target)) {
                // Another view (a projection override, another headset) moves the goal; small drift does not.
                const auto goal = want(s.original->value);
                if (!goal || std::abs(*goal - s.target) <= 0.02f * std::abs(s.target)) return;
                write(*current, *goal, io);
                return;
            }
            if (window_count == 0 || now_ms - window_start_ms > readopt_window_ms) { window_start_ms = now_ms; window_count = 0; }
            if (++window_count > readopt_limit) { abandon(Code::GameKeepsChanging); return; }
            ++s.readopts;
            s.owned = false; s.original.reset();
            apply(current, io, want);
            return;
        }
        if (!wanted) { s.code = Code::Off; return; }
        if (!eligible) { s.code = Code::Waiting; return; }
        if (conflict) { s.code = Code::TestActive; return; }
        apply(io.read(), io, want);
    }
private:
    static bool valid(const std::optional<Sample>& value) {
        return value && value->identity && std::isfinite(value->value) && !value->text.empty();
    }
    static bool close_to(float a, float b) { return std::abs(a - b) <= 0.0005f * (std::max)(1.f, std::abs(b)); }
    void block(Code code) { s.blocked = true; s.code = code; }
    void abandon(Code code) { s.owned = false; s.original.reset(); block(code); }
    void release(Code code) { s.owned = false; s.original.reset(); s.code = code; }
    template<class IO, class Want> void apply(const std::optional<Sample>& before, IO& io, Want&& want) {
        if (!valid(before)) { block(Code::Unavailable); return; }
        const auto goal = want(before->value);
        if (!goal || !std::isfinite(*goal)) { s.code = Code::Waiting; return; }
        s.original = before; s.owned = true;
        if (close_to(before->value, *goal)) { s.target = *goal; s.code = Code::AlreadySet; return; }
        write(*before, *goal, io);
    }
    template<class IO> void write(const Sample& before, float goal, IO& io) {
        s.target = goal;
        wchar_t text[64]{};
        swprintf(text, 64, L"%.6g", goal); // "1" for an integer setting, not "1.000000".
        io.write(before, text);
        const auto after = io.read();
        if (!valid(after)) { block(Code::ApplyFailed); return; } // Unknown: keep the original to restore.
        if (after->identity != before.identity) { abandon(Code::PointerChanged); return; }
        if (close_to(after->value, goal)) { s.code = Code::Applied; return; }
        if (close_to(after->value, s.original->value)) { abandon(Code::ApplyFailed); return; }
        block(Code::ApplyFailed); // Neither value: keep the original to restore.
    }
    template<class IO> void restore(IO& io) {
        const auto current = io.read();
        if (!valid(current)) { block(Code::RestoreFailed); return; }
        if (current->identity != s.original->identity) { abandon(Code::PointerChanged); return; }
        if (!close_to(current->value, s.target)) { release(Code::LeftChanged); return; }
        if (!close_to(current->value, s.original->value)) {
            io.write(*current, s.original->text);
            const auto after = io.read();
            if (!valid(after) || after->identity != s.original->identity || !close_to(after->value, s.original->value)) {
                block(Code::RestoreFailed); return;
            }
        }
        release(Code::Restored);
    }
    Status s;
    uint64_t window_start_ms{};
    uint32_t window_count{};
};
} // namespace wuwa_view_detail
