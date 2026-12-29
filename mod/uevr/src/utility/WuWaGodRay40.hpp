#pragma once
// The god-ray pass on game 4.0, PE timestamp 0x6b203acb (23 Dec 2026): the hook goes to this address and only when
// every byte of the function matches. Another 4.0 build (a hotfix, another client; WuWaBuild40.hpp) must have it found by
// the 4.0 self-port, unchanged apart from moved targets. Without that the 3.7/3.8 pattern search in WuWaGodRay.hpp
// runs, finds nothing on 4.0 and leaves the pass alone.
// 3.8 0x37abe30 -> 4.0 0x4004a90, the same 0x4f0 bytes and 281 instructions. Besides moved call targets and
// RIP displacements only four operands differ, none read by our hook: view +0xcacc -> +0xcafc and
// +0xc7d0 -> +0xc800, one RHI vtable slot (+0x618 -> +0x610) and a size (0x100 -> 0x128).
// The pass still reads renderer Views at +0x110, FOV at view +0xca4 and the matrix at +0x520; the view
// constructor (0x5274250 -> 0x5b8ae30, 1327 instructions) writes every field below +0xe00 where 3.8 did.
// Evidence: docs/RENDER-4.0-PORT.md, dev/test_god_ray40.cpp. Pure (no Windows), so the test uses this file.
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "WuWaBuild40.hpp"
#include "WuWaRender38.hpp"

namespace wuwa_god_ray_40 {
using wuwa_build_40::Build;
inline constexpr uint32_t timestamp = wuwa_build_40::timestamp;
inline constexpr uint32_t pass = 0x4004a90, size = 0x4f0, views = 0x110;
inline constexpr uint64_t hash = 0x9963be1593b61750ULL;
// The live RVA of the pass on a 4.0 build, or nothing when it is not there or differs from the reviewed code.
template<class Read> std::optional<uint32_t> locate(const Build& build, Read read) {
    if (build.sibling()) return build.unchanged(pass, size, hash) ? build.at(pass) : std::nullopt;
    if (!build.reviewed()) return std::nullopt;
    std::vector<uint8_t> bytes(size);
    return read(pass, std::span<uint8_t>{bytes}) && wuwa_render_38::fingerprint(bytes) == hash ?
        std::optional<uint32_t>{pass} : std::nullopt;
}
} // namespace wuwa_god_ray_40
