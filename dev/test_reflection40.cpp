// The reviewed 4.0 reflection correction (WuWaRender40.hpp and layout_40) against the 3.7 and 4.0 mapped
// images: the exact-code gate and its refusals, every hook place and field offset read back from the game's own
// instructions, and the decisions on made-up game objects in both layouts. The captures stay outside the repo.
// This proves the right code and fields are used; only the headset shows whether both eyes' mirrors agree.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include "../mod/uevr/src/utility/WuWaReflectionHistory.hpp"
#include "../mod/uevr/src/utility/WuWaRender40.hpp"

namespace r40 = wuwa_render_40;
namespace proj = wuwa_reflection_projection;
namespace hist = wuwa_reflection_history;

static int failed = 0;
static void check(bool ok, const char* name, uint64_t at = 0) {
    if (!ok) { std::printf("FAIL %s %llx\n", name, static_cast<unsigned long long>(at)); ++failed; }
}

// Sparse game memory: unset bytes are unreadable, like an unmapped page.
struct Memory {
    std::map<uintptr_t, uint8_t> bytes;
    template<class T> void set(uintptr_t at, T value) {
        const auto* p = reinterpret_cast<const uint8_t*>(&value);
        for (size_t i = 0; i < sizeof(T); ++i) bytes[at + i] = p[i];
    }
    template<class T> bool operator()(uintptr_t at, T& out) const {
        auto* p = reinterpret_cast<uint8_t*>(&out);
        for (size_t i = 0; i < sizeof(T); ++i) {
            const auto it = bytes.find(at + i);
            if (it == bytes.end()) return false;
            p[i] = it->second;
        }
        return true;
    }
};

static void decisions(const proj::Layout& at, const char* name) {
    constexpr uintptr_t renderer = 0x100000, capture = 0x200000, view = 0x300000, mirrored = 0x400000, state = 0x500000,
        family = 0x600000, component = 0x700000, proxy = 0x800000, output = 0x900000, plane = 0xa00000, scene = 0xb00000;
    const proj::Matrix eye{0.8f,0,0,0, 0,1.1f,0,0, 0.2f,-0.1f,0,1, 0,0,10,0}, flat{0.8f,0,0,0, 0,0.8f,0,0, 0,0,0,1, 0,0,10,0};
    Memory good;
    for (const auto r : {renderer, capture}) {
        good.set(r + at.views, r == renderer ? view : mirrored); good.set(r + at.view_count, int32_t{1});
        if (at.shared_mirror) good.set(r + at.scene, scene);
    }
    if (at.shared_mirror) good.set(scene + at.shared_mirror, uint8_t{0});
    for (const auto v : {view, mirrored}) {
        const uint8_t is_capture = v == mirrored;
        good.set(v, family); good.set(v + 8, state); good.set(v + 0xc90, int32_t{2});
        good.set(v + 0x2f8, proj::Rect{0, 0, 2560, 2560});
        for (uint32_t b = 0xfea; b <= 0xff0; ++b) good.set(v + b, uint8_t{0});
        good.set(v + 0xfea, is_capture); good.set(v + at.planar, is_capture);
        good.set(v + at.instanced, uint8_t{0}); good.set(v + at.multiview, uint8_t{0});
        good.set(v + 0x320, eye); good.set(v + 0x3e0, proj::Matrix{});
    }
    good.set(component + at.proxy, proxy); good.set(component + at.extra_fov, 0.0f); good.set(proxy + at.custom, uint8_t{1});
    good.set(output, flat); good.set(plane, std::array<float, 4>{0, 0, 1, -50});

    const auto plan = [&](const Memory& m) { return proj::plan(at, renderer, view, component, output, m); };
    const auto refresh = [&](const Memory& m) { return hist::needs_single_view_refresh(at, renderer, capture, proxy, plane, m); };
    const auto p = plan(good);
    check(p.has_value(), name, 1);
    if (p) for (int i = 0; i < 16; ++i)
        check(p->after[i] == (i == 0 || i == 5 || i == 8 || i == 9 ? eye[i] : flat[i]), "the eye's XY projection only", i);
    check(refresh(good), name, 2);
    check(!proj::shared_mirror(at, renderer, good), "an ordinary map is not shared");
    const auto both_refuse = [&](const char* what, auto change) {
        auto m = good; change(m); check(!plan(m), what, 1); check(!refresh(m), what, 2);
    };
    both_refuse("a planar main view", [&](Memory& m) { m.set(view + at.planar, uint8_t{1}); });
    both_refuse("a reflection-capture main view", [&](Memory& m) { m.set(view + at.reflection_capture, uint8_t{1}); });
    both_refuse("a scene-capture main view", [&](Memory& m) { m.set(view + 0xfea, uint8_t{1}); });
    both_refuse("an instanced main view", [&](Memory& m) { m.set(view + at.instanced, uint8_t{1}); });
    both_refuse("a multiview main view", [&](Memory& m) { m.set(view + at.multiview, uint8_t{1}); });
    both_refuse("two main views", [&](Memory& m) { m.set(renderer + at.view_count, int32_t{2}); });
    both_refuse("a mono pass", [&](Memory& m) { m.set(view + 0xc90, int32_t{0}); });
    both_refuse("an ordinary planar reflection", [&](Memory& m) { m.set(proxy + at.custom, uint8_t{0}); });
    // The log names the check that left a mirror alone, with the value that did not fit.
    const auto why = [&](const char* what, proj::Skip skip, double value, auto change) {
        auto m = good; change(m); proj::Reason reason;
        check(!proj::plan(at, renderer, view, component, output, m, &reason) && reason.skip == skip && reason.value == value, what, static_cast<uint64_t>(reason.skip));
    };
    why("why: two views", proj::Skip::views, 2, [&](Memory& m) { m.set(renderer + at.view_count, int32_t{2}); });
    why("why: no view state", proj::Skip::state, 0, [&](Memory& m) { m.set(view + 8, uintptr_t{0}); });
    why("why: a mono pass", proj::Skip::pass, 0, [&](Memory& m) { m.set(view + 0xc90, int32_t{0}); });
    why("why: a mirror in a mirror", proj::Skip::inner, 4, [&](Memory& m) { m.set(view + at.planar, uint8_t{1}); });
    why("why: both eyes in one view", proj::Skip::shared_eyes, 1, [&](Memory& m) { m.set(view + at.instanced, uint8_t{1}); });
    why("why: half a picture", proj::Skip::size, 2560, [&](Memory& m) { m.set(view + 0x2f8, proj::Rect{2560, 0, 5120, 2560}); });
    why("why: no mirror proxy", proj::Skip::component, 0, [&](Memory& m) { m.set(component + at.proxy, uintptr_t{0}); });
    why("why: an ordinary planar reflection", proj::Skip::other_mirror, 0, [&](Memory& m) { m.set(proxy + at.custom, uint8_t{0}); });
    why("why: a widened capture", proj::Skip::wider, 5, [&](Memory& m) { m.set(component + at.extra_fov, 5.0f); });
    why("why: an off-centre capture", proj::Skip::projection, 0.5, [&](Memory& m) { auto off = flat; off[8] = 0.5f; m.set(output, off); });
    auto other = good; other.set(mirrored + at.planar, uint8_t{0}); check(!refresh(other), "a capture that is not planar");
    other = good; other.set(mirrored + 0x320, flat); check(!refresh(other), "a capture with another projection");
    other = good; other.set(component + at.extra_fov, 5.0f); check(!plan(other), "a widened capture");
    if (at.shared_mirror) {
        other = good; other.set(scene + at.shared_mirror, uint8_t{1}); check(proj::shared_mirror(at, renderer, other), "the shared mirror must be seen");
        other = good; other.bytes.erase(renderer + at.scene); check(proj::shared_mirror(at, renderer, other), "an unreadable scene counts as shared");
        // The new flag 4.0 put at +0xfec says nothing about captures.
        other = good; other.set(view + 0xfec, uint8_t{1}); check(plan(other).has_value() && refresh(other), "the new +0xfec flag must not stop the correction");
    }
    constexpr uintptr_t stack = 0xc00000, frame = stack + 0x100, caller = 0xd00000;
    Memory f; f.set(frame + at.factory_caller, caller); f.set(stack + at.factory_count, int32_t{1});
    const hist::Eye second{state, component, 1, true};
    const auto factory = [&](const Memory& m, uintptr_t want, uint64_t index) { return hist::accepts_factory(at, second, component, frame, stack, want, index, m); };
    check(factory(f, caller, 0), "the capture builder's own factory call");
    check(!factory(f, caller + 1, 0), "another caller of the factory");
    check(!factory(f, caller, 1), "another view index");
    f.set(stack + at.factory_count, int32_t{2}); check(!factory(f, caller, 0), "two capture views");
}

static bool load(const char* path, std::vector<uint8_t>& out) {
    std::ifstream in(path, std::ios::binary);
    if (in) out.assign(std::istreambuf_iterator<char>(in), {});
    return !out.empty();
}

int main() {
    decisions(proj::layout_37, "3.7 layout must accept the eye");
    decisions(proj::layout_40, "4.0 layout must accept the eye");
    const auto unreadable = [](uint32_t, std::span<uint8_t>) { return false; };
    const auto& first = r40::ranges.front();
    for (const uint32_t build : {0x6ace6377u, 0x6ae17e03u, 0x6b203accu}) {
        check(!r40::check(build, first.reference, first.reference_size, first.reference_hash, unreadable), "another build keeps its own checker", build);
        check(!r40::address(build, first.reference), "another build keeps its own addresses", build);
    }
    check(r40::check(r40::timestamp, first.reference, first.reference_size, first.reference_hash, unreadable) == false, "unreadable code must refuse");
    check(!r40::check(r40::timestamp, 0x1000, 0x40, 0, unreadable), "an unlisted range keeps the generic rule");

    std::vector<uint8_t> old_image, image;
    if (!load("../data/game-3.7-6ace6377/client-6ace6377-kuro.bin", old_image) || !load("../data/game-4.0/client-6b203acb-kuro.bin", image)) {
        std::printf("SKIP captures (not available); %d failures\n", failed);
        return failed ? 1 : 0;
    }
    const auto read = [&](uint32_t rva, std::span<uint8_t> out) {
        if (uint64_t(rva) + out.size() > image.size()) return false;
        std::memcpy(out.data(), image.data() + rva, out.size()); return true;
    };
    for (const auto& r : r40::ranges) {
        check(wuwa_render_38::fingerprint({old_image.data() + r.reference, r.reference_size}) == r.reference_hash, "3.7 source range", r.reference);
        const auto verify = [&](uint64_t hash) { return r40::check(r40::timestamp, r.reference, r.reference_size, hash, read); };
        check(verify(r.reference_hash) == true, "reviewed range must match the capture", r.live);
        check(verify(r.reference_hash ^ 1) == false, "changed source contract must refuse", r.live);
        image[r.live + r.size - 1] ^= 1; check(verify(r.reference_hash) == false, "changed code byte must refuse", r.live); image[r.live + r.size - 1] ^= 1;
        const bool piece = r.reference == 0x52677f8 || r.reference == 0x54cc6a9 || r.reference == 0x54ccad7 || r.reference == 0x41024ed;
        check(piece || image[r.live + r.size] == 0xcc || r.live == 0x431c5d0 || r.live == 0x45b3850 || r.live == 0x4321b20, "range ends at padding", r.live);
    }
    const auto live = [](uint32_t reference) { return r40::address(r40::timestamp, reference).value_or(0); };
    const auto u32 = [&](uint32_t rva) { uint32_t v{}; std::memcpy(&v, image.data() + rva, 4); return v; };
    // The instruction at rva starts with these opcode bytes and then holds this 32-bit field offset.
    const auto uses = [&](uint32_t rva, std::initializer_list<uint8_t> op, uint32_t offset, const char* name) {
        check(std::equal(op.begin(), op.end(), image.begin() + rva) && u32(rva + uint32_t(op.size())) == offset, name, rva);
    };
    const auto target = [&](uint32_t rva) { return rva + 5 + u32(rva + 1); };
    const uint32_t builder = live(0x3d86450), factory = live(0x3f8a200), deferred = live(0x3d889c0), mobile = live(0x3d884b0);
    constexpr const auto& at = proj::layout_40;
    // Which builder: the dispatcher sends SingleActive maps (world settings +0x344 == 1) elsewhere.
    uses(0x4321580 + 0x30, {0x80, 0xb8}, 0x344, "dispatcher tests the map's mirror mode");
    check(target(0x4321580 + 0x54) == 0x431e430 && target(0x4321580 + 0x71) == builder, "ordinary maps use the hooked builder");
    // Hook places.
    check(target(live(0x3d8781d) - 5) == live(0x3f63e70), "projection hook follows the projection helper");
    uses(live(0x3d8781d), {0x41, 0x8b, 0x84, 0x1e}, 0xc90, "projection hook: view in rbx, byte offset in r14");
    uses(builder + 0x1385, {0x48, 0x8d, 0x85}, 0x3e0, "capture projection at rbp+3e0");
    check(image[builder + 0xb2] == 0x4c && image[builder + 0xb3] == 0x89 && image[builder + 0xb4] == 0x45 && image[builder + 0xb5] == 0x28, "renderer kept at rbp+28");
    check(target(live(0x3d87c23) - 5) == factory, "factory return address");
    check(target(live(0x3f8a510)) == live(0x4fe5fa0), "history hook is the GetViewState call");
    check(image[live(0x3d88d4d)] == 0x0f && image[live(0x3d88d4d) + 1] == 0x8e && image[live(0x3d88d4d) - 3] == 0x83 && image[live(0x3d88d4d) - 2] == 0xf9 && image[live(0x3d88d4d) - 1] == 1, "deferred: cmp ecx,1; jle");
    uses(live(0x3d8870f) - 7, {0x83, 0xbb}, at.view_count, "mobile: cmp [capture+count],1; jle");
    check(image[live(0x3d8870f) - 1] == 1 && image[live(0x3d8870f)] == 0x0f && image[live(0x3d8870f) + 1] == 0x8e, "mobile: jle");
    // Field offsets.
    uses(builder + 0x3e9, {0x49, 0x8b, 0x9d}, at.proxy, "component's mirror proxy");
    uses(builder + 0x1365, {0xf3, 0x41, 0x0f, 0x10, 0x95}, at.extra_fov, "component's extra FOV");
    uses(0x5ad82a0 + 0x42b, {0x88, 0x83}, at.custom, "proxy constructor writes the custom flag");
    uses(factory + 0x441, {0x41, 0xc6, 0x85}, 0xfea, "factory marks a scene capture");
    uses(factory + 0x496, {0x45, 0x88, 0xbd}, at.planar, "factory writes its planar argument");
    uses(factory + 0x9, {0x49, 0x8d, 0xab}, uint32_t(-int32_t(at.factory_caller)), "factory frame: return address");
    check(image[factory + 0x6d] == 0x89 && image[factory + 0x70] == at.factory_count, "factory frame: view count");
    uses(0x5b8ae30 + 0x18f4, {0x88, 0x83}, at.instanced, "view constructor: instanced");
    uses(0x5b8ae30 + 0x18fa, {0x88, 0x83}, at.multiview, "view constructor: multiview");
    check(image[deferred + 0xea] == 0x48 && image[deferred + 0xeb] == 0x8b && image[deferred + 0xec] == 0x59 && image[deferred + 0xed] == at.scene, "renderer's scene");
    uses(0x431be50 + 0x628, {0x80, 0xbf}, at.shared_mirror, "scene's shared-mirror byte");
    std::printf("4.0 reflections: %zu ranges, %zu sites, two layouts; %d failures\n", r40::ranges.size(), r40::sites.size(), failed);
    return failed ? 1 : 0;
}
