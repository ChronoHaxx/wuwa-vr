// Far lighting on 3.7, 3.8 and 4.0: where the one-eye rebuild detector (WuWaClvMismatch.hpp) reads, taken from the
// games' own instructions. Each constructor zeroes the volume's texture groups with the same loop: two groups of three
// pointers and a number, then a third group. The captures stay outside the repo. This proves the places; only the game
// shows whether both eyes' far lighting stays equal.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include "../mod/uevr/src/utility/WuWaRender40.hpp"
#include "../mod/uevr/src/utility/WuWaClvRefreshPolicy.hpp"

int main() {
    int failed = 0;
    const auto check = [&](bool ok, const char* name, uint32_t at = 0) { if (!ok) { std::printf("FAIL %s %x\n", name, at); ++failed; } };
    {   // The numbers are not pointers and must not decide; a pointer that is not one makes the volume unreadable.
        using wuwa_clv::volume_fold;
        std::array<uint64_t, 12> slots{0x20000008, 0x20000010, 0x20000018, 3, 0x20000020, 0x20000028, 0x20000030, 0xffffffff00000001, 0, 0, 0, 7};
        const auto value = volume_fold(0x30000000, slots);
        check(value != 0, "numbers between the pointers made the volume unreadable");
        for (const size_t number : {3u, 7u, 11u}) { auto other = slots; other[number] ^= 0x55; check(volume_fold(0x30000000, other) == value, "a number counted", uint32_t(number)); }
        for (const size_t pointer : {0u, 1u, 2u, 4u, 5u, 6u, 8u, 9u, 10u}) {
            auto other = slots; other[pointer] += 0x100000; check(volume_fold(0x30000000, other) != value, "a new texture was missed", uint32_t(pointer));
            other = slots; other[pointer] = 0x20000001; check(volume_fold(0x30000000, other) == 0, "a crooked pointer was accepted", uint32_t(pointer));
            other[pointer] = 0x48; check(volume_fold(0x30000000, other) == 0, "a small number was accepted as a pointer", uint32_t(pointer));
        }
        check(volume_fold(0x30000040, slots) != value, "a new volume was missed");
    }
    struct Build { const char* path; uint32_t site; std::vector<uint8_t> code; uint32_t volume, constructor, textures, size_site, size; };
    const Build builds[]{
        {"../data/game-3.7-6ace6377/client-6ace6377-kuro.bin", 0x3eaf373, {0x48, 0x81, 0xc6, 0xa8, 0x27, 0, 0}, 0x27a8, 0x3ea62f0, 0xd0, 0x3eaf5e4, 0x2c8},
        {"../data/game-3.8/client-6ae17e03-kuro.bin", wuwa_render_38::clv_site, {wuwa_render_38::clv_code.begin(), wuwa_render_38::clv_code.end()},
            wuwa_render_38::clv_state_volume_offset, 0x3be7cf0, 0xd0, 0x3bf40e0, 0x2c8},
        {"../data/game-4.0/client-6b203acb-kuro.bin", wuwa_render_40::clv_site, {wuwa_render_40::clv_code.begin(), wuwa_render_40::clv_code.end()},
            wuwa_render_40::clv_state_volume_offset, 0x4476780, wuwa_render_40::clv_volume_textures_offset, 0x44836b8, 0x308},
    };
    int seen = 0;
    for (const auto& b : builds) {
        std::ifstream in(b.path, std::ios::binary);
        if (!in) { std::printf("SKIP %s (not available)\n", b.path); continue; }
        const std::vector<uint8_t> image{std::istreambuf_iterator<char>(in), {}};
        ++seen;
        const auto u32 = [&](uint32_t rva) { uint32_t v{}; std::memcpy(&v, image.data() + rva, 4); return v; };
        const auto has = [&](uint32_t from, uint32_t size, const std::vector<uint8_t>& want) {
            const auto end = image.begin() + from + size;
            return std::search(image.begin() + from, end, want.begin(), want.end()) != end;
        };
        check(std::equal(b.code.begin(), b.code.end(), image.begin() + b.site), "far-lighting site", b.site);
        check(u32(b.site + uint32_t(b.code.size()) - 4) == b.volume, "place of the volume in the view state", b.site);
        check(image[b.size_site] == 0xb9 && u32(b.size_site + 1) == b.size, "size of the volume", b.size_site);
        // lea rax,[rcx+textures] ... mov [rax],r10; mov [rax+8],r10; mov [rax+0x10],r10; mov [rax+0x18],r10d; lea rax,[rax+0x20]
        check(has(b.constructor, 0x140, {0x48, 0x8d, 0x81, uint8_t(b.textures), uint8_t(b.textures >> 8), 0, 0}), "first texture group", b.constructor);
        check(has(b.constructor, 0x140, {0x4c, 0x89, 0x10, 0x4c, 0x89, 0x50, 0x08, 0x4c, 0x89, 0x50, 0x10, 0x44, 0x89, 0x50, 0x18, 0x48, 0x8d, 0x40, 0x20}),
            "three pointers and a number", b.constructor);
        // The third group: mov [rcx+textures+0x40],r10 and its number at +0x58.
        const auto third = b.textures + 0x40, number = b.textures + 0x58;
        check(has(b.constructor, 0x180, {0x4c, 0x89, 0x91, uint8_t(third), uint8_t(third >> 8), 0, 0}), "third texture group", b.constructor);
        check(has(b.constructor, 0x180, {0x44, 0x89, 0x91, uint8_t(number), uint8_t(number >> 8), 0, 0}), "the third group's number", b.constructor);
    }
    std::printf("far lighting: %d game versions, volume and texture places; %d failures\n", seen, failed);
    return failed ? 1 : 0;
}
