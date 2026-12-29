#pragma once
#include "WuWaPlanarSnapshot.hpp"
#include <cmath>
#include <iterator>
#include <optional>

namespace wuwa_reflection_projection {
using wuwa_planar_probe::Matrix;
using wuwa_planar_probe::Rect;
// Where one game version keeps the fields these checks read. Everything not listed is the same in 3.7 and 4.0.
struct Layout {
    uint32_t views, view_count;              // renderer
    uint32_t scene, shared_mirror;           // renderer -> scene; scene byte for 4.0's SingleActive mode (0: no such mode)
    uint32_t reflection_capture, planar;     // view: other capture kinds
    uint32_t instanced, multiview;           // view
    uint32_t proxy, extra_fov;               // reflection component
    uint32_t custom;                         // mirror proxy: Kuro custom reflection
    uint32_t factory_caller, factory_count;  // view factory frame: return address from rbp, view count from rsp
};
inline constexpr Layout layout_37{0x108,0x110, 0,0, 0xfec,0xfed, 0xffe,0x1000, 0x368,0x330, 0x168, 0x558,0x78};
// 4.0 put a new flag at view +0xfec, so the two capture kinds moved by one byte. The factory writes its
// "planar" argument to +0xfed in 3.7 and to +0xfee in 4.0.
inline constexpr Layout layout_40{0x110,0x118, 0x10,0x4290, 0xfed,0xfee, 0x100e,0x1010, 0x398,0x33c, 0x1f8, 0x538,0x40};

// True when this renderer's map uses the shared mirror. Unreadable counts as shared: the caller then does nothing.
template<class Read> bool shared_mirror(const Layout& at, uintptr_t renderer, Read read) {
    if (!at.shared_mirror) return false;
    uintptr_t scene{};
    uint8_t shared{};
    return !renderer || renderer > UINTPTR_MAX-0x100 || !read(renderer+at.scene,scene) || !scene ||
        scene > UINTPTR_MAX-0x10000 || !read(scene+at.shared_mirror,shared) || shared != 0;
}
struct Plan { uintptr_t output{}, view{}, state{}; Matrix before{}, after{}; };

// Why plan() leaves a mirror alone. The log names it: on 4.0 the only mirror seen so far (23 Dec 2026, simulator, 1269
// captures) was left alone, and nothing said for which of these reasons.
enum class Skip : uint8_t { frame, views, state, pass, inner, shared_eyes, size, component, other_mirror, wider, projection, count };
inline constexpr const char* skip_names[]{"frame", "views", "view_state", "pass", "capture_in_capture", "shared_eyes", "size",
    "component", "other_mirror", "wider_fov", "projection"};
static_assert(std::size(skip_names) == static_cast<size_t>(Skip::count));
struct Reason { Skip skip{Skip::count}; double value{}; }; // the value that did not fit

inline bool perspective(const Matrix& m) noexcept {
    for (const auto x : m) if (!std::isfinite(x)) return false;
    if (m[0] < .0001f || m[0] > 100.f || m[5] < .0001f || m[5] > 100.f ||
        std::abs(m[8]) > 2.f || std::abs(m[9]) > 2.f || m[14] <= 0.f ||
        std::abs(m[11]-1.f) > .00001f) return false;
    for (const auto i : {1,2,3,4,6,7,12,13,15}) if (std::abs(m[i]) > .00001f) return false;
    return true;
}

// Exact capture-producer contract. It constructs a symmetric
// projection from atan(1 / mainView.M00), discarding the main eye's M11 and
// optical-centre terms. For the custom screen-UV reflection, keep that eye's
// XY projection. The mirrored camera, clipping/depth, proxy and texture stay
// owned by the game. Other planar effects and multi-view atlases are excluded.
template<class Read>
std::optional<Plan> plan(const Layout& at, uintptr_t renderer, uintptr_t view, uintptr_t component,
                         uintptr_t output, Read read, Reason* reason = nullptr) {
    const auto no = [reason](Skip skip, double value = 0.0) {
        if (reason) *reason = {skip, value};
        return std::optional<Plan>{};
    };
    auto field = [&](uintptr_t base, uintptr_t offset, auto& value) {
        return base && offset <= UINTPTR_MAX-base && sizeof(value) <= UINTPTR_MAX-(base+offset) &&
            read(base+offset, value);
    };
    uintptr_t first{}, family{}, state{}, proxy{};
    int32_t count{}, pass{};
    uint8_t custom{}, instanced{}, multiview{}, scene_capture{}, reflection_capture{}, planar{};
    Rect rect{};
    float extra_fov{};
    Matrix source{}, capture{};
    if (!field(renderer,at.views,first) || first != view || !view ||
        !field(renderer,at.view_count,count) || count != 1) return no(Skip::views,count);
    if (!field(view,0,family) || !family || !field(view,8,state) || !state) return no(Skip::state);
    if (!field(view,0xc90,pass) || (pass != 2 && pass != 3)) return no(Skip::pass,pass);
    if (!field(view,0xfea,scene_capture) || scene_capture ||
        !field(view,at.reflection_capture,reflection_capture) || reflection_capture ||
        !field(view,at.planar,planar) || planar) return no(Skip::inner,scene_capture+2*reflection_capture+4*planar);
    if (!field(view,at.instanced,instanced) || instanced || !field(view,at.multiview,multiview) || multiview)
        return no(Skip::shared_eyes,instanced+2*multiview);
    if (!field(view,0x2f8,rect) || rect[0] != 0 || rect[1] != 0 ||
        rect[2] <= 0 || rect[3] <= 0 || rect[2] > 32768 || rect[3] > 32768) return no(Skip::size,rect[0]);
    if (!field(component,at.proxy,proxy) || !proxy || !field(proxy,at.custom,custom)) return no(Skip::component);
    if (custom != 1) return no(Skip::other_mirror,custom);
    if (!field(component,at.extra_fov,extra_fov) ||
        !std::isfinite(extra_fov) || std::abs(extra_fov) > .001f) return no(Skip::wider,extra_fov);
    if (!field(view,0x320,source) || !field(output,0,capture) ||
        !perspective(source) || !perspective(capture) ||
        std::abs(capture[8]) > .00001f || std::abs(capture[9]) > .00001f) return no(Skip::projection,capture[8]);
    // The proxy's texture (+0x160, 4.0: +0x1f0) is the render thread's published output. The producer clears
    // it before this hook and rendering republishes it later; it cannot gate
    // construction of the new capture or selection of its per-eye history.
    Plan p{output,view,state,capture,capture};
    for (const auto i : {0,5,8,9}) p.after[i] = source[i];
    return p;
}
} // namespace wuwa_reflection_projection
