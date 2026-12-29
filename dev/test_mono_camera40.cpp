// The reviewed 4.0 native mono camera and cutscene framing (WuWaRender40.hpp) against the 3.7 and 4.0 mapped
// images: the exact-code gate, its refusals, and the stack places our hook reads, taken from the game's own
// instructions. The captures stay outside the repo. This proves the hook reads the right values; only the game
// shows how the picture looks.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include "../mod/uevr/src/utility/WuWaRender40.hpp"

namespace r40 = wuwa_render_40;
int main() {
    int failed = 0;
    const auto check = [&](bool ok, const char* name, uint32_t at = 0) { if (!ok) { std::printf("FAIL %s %x\n", name, at); ++failed; } };
    constexpr std::array<uint32_t, 9> wanted{0x526f1a0, 0x4eba980, 0x5669f50, 0x55d57a0, 0x56354c0, 0x52677f8, 0x54cc6a9, 0x54ccad7, 0x41024ed};
    const auto load = [](const char* path, std::vector<uint8_t>& out) {
        std::ifstream in(path, std::ios::binary);
        if (in) out.assign(std::istreambuf_iterator<char>(in), {});
        return !out.empty();
    };
    std::vector<uint8_t> old_image, image;
    for (const auto reference : wanted) {
        const auto r = std::find_if(r40::ranges.begin(), r40::ranges.end(), [&](const auto& x) { return x.reference == reference; });
        check(r != r40::ranges.end(), "listed", reference);
        check(r40::address(r40::timestamp, reference).has_value(), "placed on 4.0", reference);
        check(!r40::address(0x6ae17e03, reference), "not used on 3.8", reference);
    }
    if (!load("../data/game-3.7-6ace6377/client-6ace6377-kuro.bin", old_image) || !load("../data/game-4.0/client-6b203acb-kuro.bin", image)) {
        std::printf("SKIP real captures (not available); %d failures\n", failed); return failed ? 1 : 0;
    }
    const auto read = [&](uint32_t rva, std::span<uint8_t> out) {
        if (uint64_t(rva) + out.size() > image.size()) return false;
        std::memcpy(out.data(), image.data() + rva, out.size()); return true;
    };
    for (const auto reference : wanted) {
        const auto& r = *std::find_if(r40::ranges.begin(), r40::ranges.end(), [&](const auto& x) { return x.reference == reference; });
        check(wuwa_render_38::fingerprint({old_image.data() + r.reference, r.reference_size}) == r.reference_hash, "3.7 contract", reference);
        const auto ok = [&] { return r40::check(r40::timestamp, reference, r.reference_size, r.reference_hash, read).value_or(false); };
        check(ok(), "4.0 code", reference);
        check(!r40::check(r40::timestamp, reference, r.reference_size + 1, r.reference_hash, read).value_or(false), "another contract", reference);
        for (const uint32_t at : {0u, r.size / 2, r.size - 1}) { image[r.live + at] ^= 1; check(!ok(), "a changed byte must refuse", reference); image[r.live + at] ^= 1; }
    }
    // GetProjectionData: rbp = rsp0 - frame and rsp = rsp0 - size, so the locals sit at the same rbp offsets as 3.7.
    const auto s32 = [](const std::vector<uint8_t>& b, uint32_t at) { int32_t v{}; std::memcpy(&v, b.data() + at, 4); return v; };
    constexpr uint32_t old_fn = 0x526f1a0, fn = 0x591e3f0;
    const auto find = [&](const std::vector<uint8_t>& b, uint32_t start, std::initializer_list<uint8_t> want) {
        const auto first = b.begin() + start, last = first + 0x40;
        const auto it = std::search(first, last, want.begin(), want.end());
        return it == last ? 0u : uint32_t(it - b.begin() + want.size());
    };
    for (const auto* b : {&old_image, &image}) {
        const uint32_t at = b == &image ? fn : old_fn;
        const auto lea = find(*b, at, {0x48, 0x8d, 0xac, 0x24}), sub = find(*b, at, {0x48, 0x81, 0xec}); // lea rbp,[rsp+d]; sub rsp,n
        check(lea && sub && s32(*b, lea) + s32(*b, sub) == 0x100, "rbp-rsp distance", at);
    }
    check(std::equal(image.begin() + fn + 0x299, image.begin() + fn + 0x299 + 14, old_image.begin() + old_fn + 0x299), "same bytes at the camera hook");
    // CalcSceneView: mov byte [rbp+a],r13b ; movss xmm0,[rbp+aspect] ; movss [rbp+b],xmm0. One init struct holds a and b.
    constexpr uint32_t piece = 0x5916a38;
    const auto constrain = s32(image, piece + 0x1b + 3), ratio = s32(image, piece + 0x3a + 4);
    check(constrain - 0x289 == 0x990 && ratio - 0x28c == 0x990, "aspect fields of the init struct");
    std::printf("4.0 mono camera: %zu ranges, frame, hook place, aspect fields; %d failures\n", wanted.size(), failed);
    return failed ? 1 : 0;
}
