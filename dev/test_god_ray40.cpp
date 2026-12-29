// The reviewed 4.0 god-ray pass (WuWaGodRay40.hpp) against the 4.0 mapped image: the exact-code gate, its
// refusals, and the fields our hook reads, taken from the game's own instructions. The capture stays outside
// the repo. This proves the hook goes to the right code; only the headset shows how the rays look.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include "../mod/uevr/src/utility/WuWaGodRay40.hpp"

namespace gr = wuwa_god_ray_40;
int main() {
    int failed = 0;
    const auto check = [&](bool ok, const char* name) { if (!ok) { std::printf("FAIL %s\n", name); ++failed; } };
    for (const uint32_t other : {0x6ace6377u, 0x6ae17e03u, 0x6b203accu}) check(!gr::Build{other}.family(), "another build must not count as 4.0");
    const gr::Build build{gr::timestamp};
    check(!gr::locate(build, [](uint32_t, std::span<uint8_t>) { return false; }), "unreadable code must refuse");

    std::ifstream in("../data/game-4.0/client-6b203acb-kuro.bin", std::ios::binary);
    if (!in) { std::printf("SKIP real capture (not available); %d failures\n", failed); return failed ? 1 : 0; }
    std::vector<uint8_t> image{std::istreambuf_iterator<char>(in), {}};
    const auto read = [&](uint32_t rva, std::span<uint8_t> out) {
        if (uint64_t(rva) + out.size() > image.size()) return false;
        std::memcpy(out.data(), image.data() + rva, out.size()); return true;
    };
    const auto u32 = [&](uint32_t rva) { uint32_t v{}; std::memcpy(&v, image.data() + rva, 4); return v; };
    const auto is = [&](uint32_t rva, std::initializer_list<uint8_t> want) { return std::equal(want.begin(), want.end(), image.begin() + rva); };
    check(u32(u32(0x3c) + 8) == gr::timestamp, "the capture must be the reviewed build");
    check(gr::locate(build, read) == gr::pass, "the reviewed pass must match the capture");
    check(!gr::locate(gr::Build{0x6ae17e03}, read), "another build must not use the 4.0 address");
    for (const uint32_t at : {0u, 0x200u, gr::size - 1}) {
        image[gr::pass + at] ^= 1; check(!gr::locate(build, read), "a changed byte must refuse"); image[gr::pass + at] ^= 1;
    }
    // mov r14,[rcx+Views]; movss xmm0,[r14+FOV]; movups xmm1,[r14+matrix].
    check(is(gr::pass + 0xd, {0x4c, 0x8b, 0xb1}) && u32(gr::pass + 0x10) == gr::views, "renderer Views offset");
    check(is(gr::pass + 0x1c9, {0xf3, 0x41, 0x0f, 0x10, 0x86}) && u32(gr::pass + 0x1ce) == 0xca4, "view FOV offset");
    check(is(gr::pass + 0x1ef, {0x41, 0x0f, 0x10, 0x8e}) && u32(gr::pass + 0x1f3) == 0x520, "view matrix offset");
    std::printf("4.0 god rays: exact pass, refusals, three field reads; %d failures\n", failed);
    return failed ? 1 : 0;
}
