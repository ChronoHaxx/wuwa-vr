#pragma once
// Distant sun shadows in both eyes at once, game 4.0 (31 Dec 2026).
//
// The game keeps the sun's shadow layers (cascades) in a store in the scene, keyed by light, eye index (view +0x2ec)
// and layer, and draws a layer again only when it is due: the camera moved far enough (0.5 m to 50 m), its interval ran
// out (0 to 139 frames), or both, within three layers a frame (r.Shadow.CacheDirectLightShadow 3). Stock stereo draws the
// layers once for both eyes. Here each eye is submitted as a family of its own, so each eye decides for itself. Once the
// two are out of step, one eye shows a new layer while the other keeps the old one until its own turn: distant shadows
// missing in one eye for up to a second in fast flight. Settings change how often, not that the eyes decide apart.
//
// So the second eye takes the first eye's decision. The hook sits in 0x4666260, where the game has just written its
// decision to the stored layer's +0x370 and is about to act on it. Everything read there is what that function read
// itself a few instructions earlier. The frame number tells a pair: the first eye is submitted first, and the second
// eye's family carries the same number, or one more where the scene frame is not rewound in between (game 4.0).
// Evidence: docs/REFERENCE.md, dev/test_shadow_follow40.cpp. Pure (no Windows), so the test uses this file.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "WuWaBuild40.hpp"
#include "WuWaRender38.hpp"

namespace wuwa_shadow_follow {
using wuwa_build_40::Build;
struct Range { uint32_t rva, size; uint64_t hash; };
inline constexpr Range ranges[]{
    {0x4666260, 0xf31, 0x6a819f29469f111fULL}, // the decision: whole function
    {0x558f63c, 0x9, 0x9b2b456c237636ebULL}, // mov rax,[view]; mov ecx,[rax+0x6c]; sub ecx,r11d: a family's frame number
};
inline constexpr uint32_t site = 0x466696a; // cmp byte [rcx],0; je keep_stored_layer
// Registers there: rcx = layer +0x370, rdi = layer, rbx = the map size wanted, r15 = view. Stack: the key, light, scene.
inline constexpr uint32_t layer_flag = 0x370, layer_size = 0x410;
inline constexpr uint32_t stack_key = 0x34, stack_light = 0x38, stack_scene = 0x58;
inline constexpr uint32_t view_eye = 0x2ec, family_frame = 0x6c;
inline constexpr uint32_t key_layer = 0xf, key_special = 0x00f00000; // scene capture, reflection, planar, other
constexpr uint32_t key_eye(uint32_t key) { return key >> 24; }

// The live RVA of the hook place on a 4.0 build, or nothing when that code is not there or differs.
template<class Read> std::optional<uint32_t> locate(const Build& build, Read read) {
    if (!build.family()) return std::nullopt;
    for (const auto& r : ranges) {
        if (build.sibling()) {
            if (!build.unchanged(r.rva, r.size, r.hash)) return std::nullopt;
            continue;
        }
        std::vector<uint8_t> bytes(r.size);
        if (!read(r.rva, std::span<uint8_t>{bytes}) || wuwa_render_38::fingerprint(bytes) != r.hash) return std::nullopt;
    }
    const auto start = build.at(ranges[0].rva);
    return start ? std::optional<uint32_t>{*start + (site - ranges[0].rva)} : std::nullopt;
}

struct Call {
    uint64_t scene;
    uint32_t light, layer, eye, frame;
    bool renew;   // what the game decided
    bool resized; // the stored layer has another size, so it cannot be kept
};
enum class Act : uint8_t { keep, renew, wait }; // keep: the game's own decision stands
struct Count {
    uint64_t pairs{}, renewed{};         // both eyes asked; the first eye renewed
    uint64_t differed{};                 // the second eye would have decided otherwise
    uint64_t apart{};                    // pairs after which the two stored layers date from different pictures
    uint64_t made_renew{}, made_wait{};  // decisions changed
    uint64_t alone{};                    // no partner in that picture
};

// Render thread only. The first eye leads and the second follows in the same picture. A renewal is held back only while
// both stored layers are known to date from one picture, so a layer can never go stale by this. Where they are not (one
// eye's image was missing, or the eyes started apart), both eyes draw the layer again at once, one layer a picture.
class Follower {
public:
    Act decide(const Call& c, bool follow) {
        Slot& s = slot(c);
        Count& n = counts[c.layer & key_layer];
        // Once both eyes were seen with one number, one more is the next picture; eight lone images in a row undo that.
        const bool same = c.frame == s.frame, next = c.eye == 1 && c.frame == s.frame + 1 && !s.one_number;
        const bool second = s.open && s.leader != c.eye && (same || next);
        if (!second) {
            if (s.open) {
                ++n.alone;
                if (++s.lone == 8) { s.lone = 0; s.one_number = false; }
            }
            s.open = true;
            s.leader = c.eye;
            s.frame = c.frame;
            const bool heal = follow && s.paired && !s.together && !c.renew && healed != c.frame;
            if (heal) { healed = c.frame; ++n.made_renew; }
            s.renew = c.renew || heal;
            s.paired = false;
            if (s.renew) s.together = false;
            return heal ? Act::renew : Act::keep;
        }
        s.open = false;
        s.paired = true;
        s.lone = 0;
        s.one_number = same;
        ++n.pairs;
        n.renewed += s.renew;
        n.differed += s.renew != c.renew;
        Act act = Act::keep;
        if (s.renew) {
            if (!c.renew && follow) act = Act::renew;
            s.together = c.renew || act == Act::renew;
        } else if (c.renew) {
            if (follow && s.together && !c.resized) act = Act::wait;
            else s.together = false;
        }
        n.made_renew += act == Act::renew;
        n.made_wait += act == Act::wait;
        n.apart += !s.together;
        return act;
    }
    std::array<Count, 16> counts{};

private:
    struct Slot {
        uint64_t scene{};
        uint32_t light{}, layer{}, leader{}, frame{};
        uint64_t used{};
        bool open{}, renew{}, together{}, one_number{}, paired{};
        uint8_t lone{};
    };
    Slot& slot(const Call& c) {
        Slot* oldest = &slots[0];
        ++clock;
        for (auto& s : slots) {
            if (s.used && s.scene == c.scene && s.light == c.light && s.layer == c.layer) { s.used = clock; return s; }
            if (s.used < oldest->used) oldest = &s;
        }
        *oldest = Slot{c.scene, c.light, c.layer};
        oldest->used = clock;
        return *oldest;
    }
    std::array<Slot, 64> slots{}; // sun and moon, up to 16 layers each, two scenes
    uint64_t clock{};
    uint32_t healed{}; // the picture in which a parted layer was last drawn again
};
} // namespace wuwa_shadow_follow
