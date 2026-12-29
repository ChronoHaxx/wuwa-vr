#pragma once
// Reviewed 4.0 code for the reflection correction (WuWaReflectionCapture.hpp) and the native mono camera with
// its cutscene framing (FFakeStereoRenderingHook.cpp), PE timestamp 0x6b203acb, 23 Dec 2026. On that build
// every byte is checked. Another 4.0 build (a hotfix, another client; WuWaBuild40.hpp) uses the same table through the 4.0
// self-port: each range must have been found there and be unchanged apart from moved targets. References are 3.7 (0x6ace6377); the reflections were
// never ported to 3.8. Three of their functions were rewritten since 3.7, so each range has its own size here.
//
// 4.0 has two capture builders, picked per map by a byte in the level's world settings (+0x344), copied to
// the scene at +0x4290. The dispatcher 0x4321580 jumps to 0x431e430 for the new "SingleActive" mode (one
// shared, cropped mirror, at most one capture a frame) and to 0x431c5d0 otherwise. Only the second continues
// the 3.7 function and only it is hooked. The refresh functions serve both, so our hook there checks the byte.
// Offsets that moved with it are wuwa_reflection_projection::layout_40. Evidence: docs/RENDER-4.0-PORT.md.
//
// The mono camera is the 3.8 code (WuWaRender38.hpp) with a stack frame 0x10 larger. rbp-rsp is still 0x100 and
// the bytes at the +0x299 hook are the same, so the locals the hook reads did not move. The projection builder
// only moved another object's fields (+0x10). CalcSceneView keeps its init struct at rbp+0x990 (3.8: +0x980)
// with the same +0x289/+0x28c fields. The other six ranges only moved.
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "WuWaBuild40.hpp"
#include "WuWaRender38.hpp"

namespace wuwa_render_40 {
using wuwa_build_40::Build;
inline constexpr uint32_t timestamp = wuwa_build_40::timestamp;
struct Range { uint32_t reference, reference_size; uint64_t reference_hash; uint32_t live, size; uint64_t hash; };
inline constexpr std::array<Range, 18> ranges{{
    {0x3d86450, 8282, 0x057f3ffc165d34d6ULL, 0x431c5d0, 0x1e60, 0x2c689fb27af214c2ULL}, // ordinary capture builder
    {0x3f63d80, 236, 0x2601eed48466472aULL, 0x459ba80, 0xec, 0x4f50d74f92990b09ULL}, // projection helper
    {0x3f63e70, 27, 0x0e63f3701c79635fULL, 0x459bb70, 0x1b, 0x0e63f3701c79635fULL}, // projection helper entry
    {0x3f8a200, 6334, 0xd51fba1853c26e41ULL, 0x45b3850, 0x1720, 0xc3f41d09be2d2fb1ULL}, // capture view factory
    {0x4fe5fa0, 293, 0x488a2aa1b097afe6ULL, 0x55f3530, 0x125, 0xa132a510b8120dcaULL}, // component GetViewState
    {0x3d884b0, 1285, 0xb03f1bcee2a88a25ULL, 0x4321600, 0x515, 0xa06be9c5040fc6e9ULL}, // mirror refresh (mobile)
    {0x3d889c0, 2853, 0x10fa026d2bc45191ULL, 0x4321b20, 0x12e3, 0x8d3b245a00d6cb35ULL}, // mirror refresh (deferred)
    {0x54e9480, 188, 0x3b3e235d5c144105ULL, 0x5ba8760, 0xbc, 0x8b1f6a54c6f9e227ULL}, // reflected view update
    {0x54e9540, 5681, 0xb7fc844380e92582ULL, 0x5ba8820, 0x1631, 0x38666e2b51ce3d50ULL}, // view matrices
    // Native mono camera and authored framing
    {0x526f1a0, 0xc7a, 0xb4296fa03fdb95beULL, 0x591e3f0, 0xc7a, 0xf7dc9fdc6f65924dULL}, // GetProjectionData
    {0x4eba980, 0x782, 0x083cde4571bb87c1ULL, 0x54c8e70, 0x782, 0x5945f2f1e5cf2d46ULL}, // view info projection builder
    {0x5669f50, 0x44, 0xd2e1723937fd68dcULL, 0x5d3f290, 0x44, 0xd2e1723937fd68dcULL}, // IsStereoEnabled helper
    {0x55d57a0, 0x22, 0x2f1e3aef861c6d36ULL, 0x5c9aca0, 0x22, 0xb580af7bc429b78fULL}, // eye-pass helper
    {0x56354c0, 0x19a, 0x859f1b3dc2a1336bULL, 0x5d0b470, 0x19a, 0x6eac8988cd1f2c3dULL}, // constrained view rectangle
    // Cutscene aspect metadata
    {0x52677f8, 0x49, 0x3e37bd2eb292a5e0ULL, 0x5916a38, 0x49, 0x051f90ea361906beULL}, // CalcSceneView aspect piece
    {0x54cc6a9, 0x5b, 0x79d0dbf2636663bcULL, 0x5b8b9e9, 0x5b, 0x79d0dbf2636663bcULL}, // view constructor, load
    {0x54ccad7, 0x4a, 0xa3c547b54c5d0cc1ULL, 0x5b8be17, 0x4a, 0xa3c547b54c5d0cc1ULL}, // view constructor, store
    {0x41024ed, 0xfa, 0x4e2509c845b2f4c1ULL, 0x470c19d, 0xfa, 0xdfc0cc9cc307c765ULL}, // LGUI draw rectangle
}};
// Hook places and one return address, all inside the ranges above.
struct Site { uint32_t reference, live; };
inline constexpr std::array<Site, 5> sites{{
    {0x3d8781d, 0x431d978}, // builder: the capture projection was just written
    {0x3d87c23, 0x431dc38}, // builder: return address of its factory call
    {0x3f8a510, 0x45b3b53}, // factory: call GetViewState(component, index)
    {0x3d88d4d, 0x4321ff6}, // deferred refresh: jle after cmp count,1
    {0x3d8870f, 0x432187f}, // mobile refresh: jle after cmp count,1
}};

// nullopt: not a 4.0 build, or a range this table does not list (the caller's own rule applies).
template<class Read> std::optional<bool> check(const Build& build, uint32_t reference, uint32_t size,
        uint64_t reference_hash, Read read) {
    if (!build.family()) return std::nullopt;
    for (const auto& r : ranges) {
        if (r.reference != reference) continue;
        if (r.reference_size != size || r.reference_hash != reference_hash) return false;
        if (build.sibling()) return build.unchanged(r.live, r.size, r.hash);
        std::vector<uint8_t> bytes(r.size);
        return read(r.live, std::span<uint8_t>{bytes}) && wuwa_render_38::fingerprint(bytes) == r.hash;
    }
    return std::nullopt;
}
template<class Read> std::optional<bool> check(uint32_t build, uint32_t reference, uint32_t size,
        uint64_t reference_hash, Read read) {
    return check(Build{build}, reference, size, reference_hash, read);
}
// A reference this table places on 4.0.
inline bool listed(uint32_t reference) {
    for (const auto& s : sites) if (s.reference == reference) return true;
    for (const auto& r : ranges) if (r.reference == reference) return true;
    return false;
}
// nullopt: not a 4.0 build, not listed (the self-port's own rule applies), or (another 4.0 build) not found there;
// live_address then refuses instead of using the 3.7 self-port.
inline std::optional<uint32_t> address(const Build& build, uint32_t reference) {
    if (!build.family()) return std::nullopt;
    for (const auto& s : sites) {
        if (s.reference != reference) continue;
        for (const auto& r : ranges) {
            if (s.live < r.live || s.live - r.live >= r.size) continue;
            const auto start = build.at(r.live);
            return start ? std::optional<uint32_t>{*start + (s.live - r.live)} : std::nullopt;
        }
        return std::nullopt; // every site lies in a range (test_self_port.cpp)
    }
    for (const auto& r : ranges) if (r.reference == reference) return build.at(r.live);
    return std::nullopt;
}
inline std::optional<uint32_t> address(uint32_t build, uint32_t reference) { return address(Build{build}, reference); }

// Far lighting: the one-eye rebuild detector's code proof (WuWaClvMismatch.hpp), in the rebuild function 0x4483400
// (3.8 0x3bf3f40): `mov rsi,[rsi+0x1ed8]; xor r12d,r12d; add rsi,0x27e8`. The volume grew from 0x2c8 to 0x308 bytes and
// its textures moved from +0xd0 to +0x110; the constructor 0x4476780 and the destructor 0x4477c50 walk them exactly as
// on 3.7 and 3.8. Evidence: docs/RENDER-4.0-PORT.md, dev/test_clv40.cpp.
inline constexpr uint32_t clv_site = 0x44834bb;
inline constexpr std::array<uint8_t, 17> clv_code{
    0x48, 0x8b, 0xb6, 0xd8, 0x1e, 0x00, 0x00, 0x45, 0x33, 0xe4, 0x48, 0x81, 0xc6, 0xe8, 0x27, 0x00, 0x00};
inline constexpr uint32_t clv_state_volume_offset = 0x27e8;
inline constexpr uint32_t clv_volume_textures_offset = 0x110;
} // namespace wuwa_render_40
