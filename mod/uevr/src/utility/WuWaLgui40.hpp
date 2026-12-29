#pragma once
// Reviewed 4.0 UI port, PE timestamp 0x6b203acb. Same job as WuWaLgui38.hpp for game 4.0: only the
// HUD, menu and viewport ranges. On that exact build every byte is checked. Another 4.0 build (a hotfix,
// another client; WuWaBuild40.hpp) uses the same table through the 4.0 self-port: each range must have been
// found there and be unchanged apart from moved call/jump targets and RIP displacements.
// 4.0 kept these functions but grew the engine records they read: the per-eye view from 0xe9b0 to
// 0xed00 bytes, the render pass from 0xf0 to 0x110. It also rewrote the texture registration
// function, so a range has its own size on 4.0.
// Evidence and review: docs/UI-4.0-PORT.md; full captures stay outside the repo.
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "WuWaBuild40.hpp"
#include "WuWaLgui38.hpp"

namespace wuwa_lgui_40 {
using wuwa_build_40::Build;
inline constexpr uint32_t timestamp = wuwa_build_40::timestamp;
// The menu pass vtable; its execute thunk is at +8 (the 4.0 self-port table finds that slot).
inline constexpr uint32_t menu_vtable = 0x88b7ec8;
// reference/reference_size/reference_hash: the 3.7 range the source asks for. live/size/hash: 4.0.
struct Range { uint32_t reference, reference_size; uint64_t reference_hash; uint32_t live, size; uint64_t hash; };
inline constexpr std::array<Range, 58> ranges{{
    {0xf09af0, 0x258, 0xedae9041b63c8f2eULL, 0xd20910, 0x258, 0x82bbc97ed0461d86ULL},
    {0x40f7df0, 0xc6, 0x1bfe801927a29ec1ULL, 0x4702f40, 0xc6, 0x322c3fc2acf845d9ULL},
    {0x4100f90, 0x31, 0x9764b7e25b4dbdffULL, 0x4706440, 0x31, 0xdc1591ca89f619e8ULL},
    {0x4100fc1, 0x176, 0x154c7e31f35be452ULL, 0x4706471, 0x176, 0x732f5568e3a81e9fULL},
    {0x4101137, 0x1f8, 0x1104a41fddee0692ULL, 0x47065e7, 0x1f8, 0x0cf9d4c351afa014ULL},
    {0x410132f, 0xec9, 0xb05c9c69401bdfdeULL, 0x47067df, 0xec9, 0x6303d704759b7831ULL},
    {0x41021f8, 0x94, 0x9db89b1c536c3f9fULL, 0x47076a8, 0x94, 0x15b5469783c2bbdaULL},
    {0x410228c, 0x119, 0xb9a080681e452e57ULL, 0x470773c, 0x119, 0xbffbd41918e70aedULL},
    {0x4118160, 0x35, 0xe2c9dadd3d2b8cdeULL, 0x4721420, 0x35, 0x84571bfd9d18d64fULL},
    {0x4118195, 0x12, 0x64fea25de494faefULL, 0x4721455, 0x12, 0xd6d866891f5dbfb7ULL},
    {0x41181a7, 0xef, 0x9b640b669c20c51dULL, 0x4721467, 0xef, 0x51298bf48230a361ULL},
    {0x4118296, 0x4ae, 0x8901ac272831fc20ULL, 0x4721556, 0x4ae, 0xc0a7dbbaaefd4142ULL},
    {0x4118744, 0x68, 0x0645cf45599474d9ULL, 0x4721a04, 0x68, 0x4fcbe2680c2e67daULL},
    {0x41187ac, 0x8e, 0xad954a13333f9b21ULL, 0x4721a6c, 0x8e, 0x5be9e471a5cb580dULL},
    {0x411883a, 0x8, 0x1e18aacede1f65daULL, 0x4721afa, 0x8, 0x1e18aacede1f65daULL},
    {0x4118842, 0xd, 0x44706d1d968d816dULL, 0x4721b02, 0xd, 0x44706d1d968d816dULL},
    {0x411884f, 0x179, 0xdda68bd12ed08663ULL, 0x4721b0f, 0x179, 0x890789a4d736084dULL},
    {0x4810e70, 0x3f, 0x2eed435c49dc4674ULL, 0x4dfa110, 0x3f, 0x19ea183a7cbff442ULL},
    {0x4827570, 0xcc, 0xcbe668816609e1d6ULL, 0x4ddc4c0, 0xcb, 0xb5a50044edafd244ULL},
    {0x482763c, 0x8, 0x03903611b3afc965ULL, 0x4ddc58b, 0x8, 0xf6e7c1525715377aULL},
    {0x4827644, 0xdc, 0x39c9c699e2ee3639ULL, 0x4ddc593, 0x17d, 0x39e37c15a8bc150eULL},
    {0x4827720, 0x192, 0x2656f0fde48bc3c8ULL, 0x4ddc710, 0x72, 0x54970f06a0fe3e2cULL},
    {0x48278b2, 0x21, 0x3f6932ffdec63580ULL, 0x4ddc782, 0x21, 0x92c85202cd3aa9c0ULL},
    {0x4840e00, 0x11e, 0x12a2d84700e9aca8ULL, 0x4df9fe0, 0x125, 0x61c20f22e3b89270ULL},
    {0x48492d0, 0x20, 0xe6463afa95503bdaULL, 0x4e02e60, 0x20, 0x182f1a9e0645f072ULL},
    {0x484dd50, 0x265, 0x98b492cdc37334b7ULL, 0x4e076a0, 0x265, 0xa415eace346eec8dULL},
    {0x485c850, 0x1d, 0x9928daf8b512d77bULL, 0x4e16e70, 0x1d, 0x24f82c44028e78b3ULL},
    {0x485c86d, 0x68, 0xced4e824f2b8e398ULL, 0x4e16e8d, 0x68, 0x9a0f45735a0d9a79ULL},
    {0x485c8d5, 0x6f, 0x06982f8cd21c0324ULL, 0x4e16ef5, 0x6f, 0xb274bdb4d62490baULL},
    {0x485c944, 0xb, 0xc018694955d28651ULL, 0x4e16f64, 0xb, 0xc018694955d28651ULL},
    {0x4810eb0, 0xdc, 0x154e16e9cd0a1fe2ULL, 0x4dc6430, 0x101, 0x5ce64f7b1a00eec2ULL},
    {0x410bfc0, 0xc, 0xeb3da8378563a66bULL, 0x47160f0, 0xc, 0x658e307675a9e09aULL},
    {0x40f7ec0, 0xc6, 0xcfdc233a2ea3d650ULL, 0x4703220, 0xc6, 0x3c6ed79453b49f6cULL},
    {0x41023b0, 0x3c, 0xf877bce57ddb07daULL, 0x470c060, 0x3c, 0x7d10e0633bac9278ULL},
    {0x41023ec, 0x1fb, 0x5570b9b8f345c208ULL, 0x470c09c, 0x1fb, 0xb4c2da942e8fe308ULL},
    {0x41025e7, 0x8c, 0x22cccbe63e95da28ULL, 0x470c297, 0x8c, 0x4e0ec349f6eeb11bULL},
    {0x4102673, 0x11a, 0x0301c777b8fbbb9aULL, 0x470c323, 0x11a, 0xfe1d0e9f0661bb86ULL},
    {0x410e580, 0x9c, 0x41722bf6178b8d15ULL, 0x47181c0, 0x9c, 0x91b16fe8086cb7cdULL},
    {0x410e61c, 0x10c, 0x1cecdb74beb3ad63ULL, 0x471825c, 0x10c, 0xdfc321d415b4eb75ULL},
    {0x410e728, 0x36, 0xf8a486ddea9d0d00ULL, 0x4718368, 0x36, 0x5ba3b8784df7869cULL},
    {0x4111dc0, 0x2a, 0xbd98528a72c9f342ULL, 0x471b8a0, 0x2a, 0x4b140f69feb8c09aULL},
    {0x4111dea, 0xef, 0xf98c5f81c0ccee05ULL, 0x471b8ca, 0xef, 0x8b655610fccf8685ULL},
    {0x4111ed9, 0x1b, 0x54bab7cfd2604a9fULL, 0x471b9b9, 0x1b, 0x54bab7cfd2604a9fULL},
    {0x4116550, 0xb9, 0x60afcb5ce23e497dULL, 0x471f810, 0xb9, 0x74c60cf32cdb639cULL},
    {0x4116609, 0x13, 0xc4914c8c1f3dd03eULL, 0x471f8c9, 0x13, 0xc4914c8c1f3dd03eULL},
    {0x411661c, 0xf, 0xd07e79efcc7a972bULL, 0x471f8dc, 0xf, 0xd07e79efcc7a972bULL},
    {0x411662b, 0x30, 0xdb0a9127fec2a53aULL, 0x471f8eb, 0x30, 0x87aaec764dc59ae2ULL},
    {0x411665b, 0x2c1, 0x48bd8fd275b256d3ULL, 0x471f91b, 0x2c1, 0xd5ae2556df58c4c6ULL},
    {0x411691c, 0x6e, 0x1e6422872a78b88fULL, 0x471fbdc, 0x6e, 0xeba476e77b3f4d89ULL},
    {0x411698a, 0x4b, 0x628d4583f007d8dbULL, 0x471fc4a, 0x4b, 0xe3601a28d13a823aULL},
    {0x41169d5, 0x8e, 0x6061598424f7f731ULL, 0x471fc95, 0x8e, 0xa5fd7de5e9d9b8d8ULL},
    {0x4116a63, 0xa, 0x64f168621e06bd1eULL, 0x471fd23, 0xa, 0x64f168621e06bd1eULL},
    {0xc63c50, 0x1b4, 0xe7bdb6a9a75d2513ULL, 0xa5add0, 0x1b4, 0xd361fb2c0e1a3483ULL},
    {0xc66cc0, 0xfc, 0x732abdc7fb02bdf7ULL, 0xa5de70, 0xfc, 0xd0dadbc40bf1fb88ULL},
    {0xc66dc0, 0x10e, 0x8c087ac36c51d260ULL, 0xa5df70, 0x10e, 0x47b974a7c20a48ddULL},
    {0xc946a0, 0x4d6, 0x0037b05e2a814eeaULL, 0xa8c0f0, 0x4d6, 0xa0bf9c13ea8a639dULL},
    {0xc94b80, 0x432, 0x8175d613282af1e9ULL, 0xa8c5d0, 0x432, 0xb005a3f2f541aa86ULL},
    {0xd58a50, 0xc5, 0x264c1229681aea07ULL, 0xb619b0, 0xc5, 0x21d18d36d45b81efULL},
}};
// Addresses that are not the start of a range. The viewport sites sit inside byte-checked ranges;
// the vtables are checked again by the slots they must hold before any hook is made.
struct Site { uint32_t reference, live; };
inline constexpr std::array<Site, 9> sites{{
    {0x7d81640, 0x860b4c0}, // render graph texture vtable
    {0x80b77c0, 0x89816e0}, // pooled texture vtable (AddRef +0x38, Release +0x40)
    {0x7feada8, menu_vtable}, // menu pass vtable (execute thunk +8)
    {0xc63d49, 0xa5aec9},   // GetProjectionMatrix
    {0xc66d81, 0xa5df31},   // view-rect getter
    {0xc66e86, 0xa5e036},   // GetViewportSize
    {0xc94863, 0xa8c2b3},   // UI point -> viewport pixels
    {0xc94d2e, 0xa8c77e},   // UI point -> normalised viewport point
    {0xd58b15, 0xb61a75},   // pointer ray's return from the view-rect getter
}};
inline constexpr wuwa_lgui_38::Layout layout{0x110, 0x118, 0xed00, 0x21c4, 0x92bc, 0x2614, 0x1ec0};

// nullopt: not a 4.0 build. On 4.0 an unlisted or modified range is refused, never accepted.
template<class Read> std::optional<bool> check(const Build& build, uint32_t reference, uint32_t size,
        uint64_t reference_hash, Read read) {
    if (!build.family()) return std::nullopt;
    for (const auto& r : ranges) {
        if (r.reference != reference || r.reference_size != size || r.reference_hash != reference_hash) continue;
        if (build.sibling()) return build.unchanged(r.live, r.size, r.hash);
        std::vector<uint8_t> bytes(r.size);
        return read(r.live, std::span<uint8_t>{bytes}) && wuwa_lgui_38::fingerprint(bytes) == r.hash;
    }
    return false;
}
template<class Read> std::optional<bool> check(uint32_t build, uint32_t reference, uint32_t size,
        uint64_t reference_hash, Read read) {
    return check(Build{build}, reference, size, reference_hash, read);
}
// A reference this table places on 4.0.
inline bool listed(uint32_t reference) {
    for (const auto& r : ranges) if (r.reference == reference) return true;
    for (const auto& s : sites) if (s.reference == reference) return true;
    return false;
}
// nullopt: not a 4.0 build, not listed, or (another 4.0 build) not found there; ui_address refuses a listed
// reference rather than falling back to the 3.7 self-port.
inline std::optional<uint32_t> address(const Build& build, uint32_t reference) {
    if (!build.family()) return std::nullopt;
    for (const auto& r : ranges) if (r.reference == reference) return build.at(r.live);
    for (const auto& s : sites) {
        if (s.reference != reference) continue;
        if (build.reviewed()) return s.live;
        // The first slot points at a function other vtables share, so the table finds the execute slot (+8).
        if (s.live == menu_vtable) {
            const auto slot = build.at(menu_vtable + 8);
            return slot ? std::optional<uint32_t>{*slot - 8} : std::nullopt;
        }
        // A place inside a range moves with it, and so does the return address right after one (0xb61a75);
        // the other two vtables are sites of their own.
        for (const auto& r : ranges) {
            if (s.live < r.live || s.live - r.live > r.size) continue;
            const auto start = build.at(r.live);
            return start ? std::optional<uint32_t>{*start + (s.live - r.live)} : std::nullopt;
        }
        return build.at(s.live);
    }
    return std::nullopt;
}
inline std::optional<uint32_t> address(uint32_t build, uint32_t reference) { return address(Build{build}, reference); }
} // namespace wuwa_lgui_40
