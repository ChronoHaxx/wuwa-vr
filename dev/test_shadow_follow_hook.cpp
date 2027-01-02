// The hook of WuWaShadowFollow.hpp in the game's own machine code, without the game: the bytes around the hook place
// come from the 4.0 mapped image (kept outside the repo), the real mid-function hook goes in, and a small bridge enters
// there with the registers and stack the game would have. Shows that the moved instructions still branch right, that the
// decision reaches the game's own test, and that no register is disturbed.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <Windows.h>
#include <safetyhook.hpp>
#include "../mod/uevr/src/utility/WuWaShadowFollow.hpp"

namespace sf = wuwa_shadow_follow;
struct Regs { uintptr_t layer, size, view; uint32_t key, light; uint64_t scene, value; uint64_t r11, r8, r9, r10, xmm3, xmm8, rcx, rdi; };
// push rbx, rdi, r15, r12, rsi; sub rsp,0x80; load everything from Regs; jmp +0 (patched to the hook place) ...
static const uint8_t enter_code[] = {
    0x53,0x57,0x41,0x57,0x41,0x54,0x56,0x48,0x81,0xec,0x80,0x00,0x00,0x00,0x48,0x89,0xce,0x48,0x8b,0x3e,0x48,0x8b,0x5e,0x08,0x4c,0x8b,0x7e,0x10,0x8b,0x56,
    0x18,0x89,0x54,0x24,0x34,0x8b,0x56,0x1c,0x89,0x54,0x24,0x38,0x48,0x8b,0x56,0x20,0x48,0x89,0x54,0x24,0x58,0x4c,0x8b,0x5e,0x28,0x4d,0x89,0xd8,0x4d,0x89,
    0xd9,0x4d,0x89,0xda,0x66,0x49,0x0f,0x6e,0xdb,0x66,0x4d,0x0f,0x6e,0xc3,0x48,0x8d,0x8f,0x70,0x03,0x00,0x00,0xe9,0x00,0x00,0x00,0x00};
// ... and the way back: store what the registers hold, restore, ret.
static const uint8_t leave_code[] = {
    0x4c,0x89,0x5e,0x30,0x4c,0x89,0x46,0x38,0x4c,0x89,0x4e,0x40,0x4c,0x89,0x56,0x48,0x66,0x0f,0xd6,0x5e,0x50,0x66,0x44,0x0f,0xd6,0x46,0x58,0x48,0x89,0x4e,
    0x60,0x48,0x89,0x7e,0x68,0x48,0x81,0xc4,0x80,0x00,0x00,0x00,0x5e,0x41,0x5c,0x41,0x5f,0x5f,0x5b,0xc3};

int main() {
    int failed = 0;
    const auto check = [&](bool ok, const char* name, uint32_t at = 0) { if (!ok) { std::printf("FAIL %s %u\n", name, at); ++failed; } };
    std::ifstream in("../data/game-4.0/client-6b203acb-kuro.bin", std::ios::binary);
    if (!in) { std::printf("SKIP real capture (not available)\n"); return 0; }
    constexpr uint32_t first = 0x4666900, count = 0x200, renew_way = 0x4666973, keep_way = 0x4666a16;
    auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x2000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    in.seekg(first);
    in.read(reinterpret_cast<char*>(page), count);
    const auto jump = [&](uint8_t* from, const uint8_t* to) { const auto d = int32_t(to - (from + 5)); *from = 0xe9; std::memcpy(from + 1, &d, 4); };
    uint8_t *enter = page + 0x1000, *leave = page + 0x1100;
    std::memcpy(enter, enter_code, sizeof(enter_code));
    std::memcpy(leave, leave_code, sizeof(leave_code));
    jump(enter + sizeof(enter_code) - 5, page + (sf::site - first));
    // Both ways out of the game's test report themselves: mov eax,1 = the layer is drawn again, mov eax,2 = it is kept.
    for (const auto [way, value] : {std::pair{renew_way, 1}, {keep_way, 2}}) {
        auto* at = page + (way - first);
        *at = 0xb8; const uint32_t v = value; std::memcpy(at + 1, &v, 4); jump(at + 5, leave);
    }
    FlushInstructionCache(GetCurrentProcess(), page, 0x2000);

    alignas(16) uint8_t layers[2][0x450]{}, views[2][0x1000]{}, family[0x100]{};
    uint32_t wanted[2]{2048, 2048};
    for (auto& v : views) { const auto f = reinterpret_cast<uintptr_t>(family); std::memcpy(v, &f, 8); }
    for (auto& l : layers) std::memcpy(l + sf::layer_size, wanted, 8);
    uint64_t salt = 0x1122334455667788;
    const auto ask = [&](uint32_t eye, uint32_t frame, bool renew, uint32_t special = 0) {
        std::memcpy(family + sf::family_frame, &frame, 4);
        layers[eye & 1][sf::layer_flag] = renew;
        Regs r{reinterpret_cast<uintptr_t>(layers[eye & 1]), reinterpret_cast<uintptr_t>(wanted), reinterpret_cast<uintptr_t>(views[eye & 1]),
            eye << 24 | special | 5, 77, 0xabc0, salt += 0x1357};
        const auto way = reinterpret_cast<int (*)(Regs*)>(enter)(&r);
        check(r.r11 == salt && r.r8 == salt && r.r9 == salt && r.r10 == salt && r.xmm3 == salt && r.xmm8 == salt && r.rdi == r.layer &&
            r.rcx == r.layer + sf::layer_flag, "a register changed", frame);
        check((way == 1) == (layers[eye & 1][sf::layer_flag] != 0) && (way == 1 || way == 2), "the way taken does not fit the decision", frame);
        return way == 1;
    };
    for (const bool renew : {false, true}) check(ask(0, 1, renew) == renew, "the game's own code before the hook");
    auto created = safetyhook::MidHook::create(page + (sf::site - first), &sf::callback);
    check(created.has_value(), "the hook could not be made");
    if (!created) return 1;
    sf::hook = std::move(*created);
    for (const bool renew : {false, true}) for (uint32_t eye : {0, 1}) check(ask(eye, 2, renew) == renew, "without stereo nothing changes");
    sf::stereo_on = true;
    check(ask(0, 3, true) && !ask(1, 3, false), "switched off, each eye decides for itself");
    sf::follow_on = true;
    check(ask(0, 4, true) && ask(1, 4, false), "the second eye draws with the first");
    check(!ask(0, 5, false) && !ask(1, 5, true), "the second eye waits with the first");
    wanted[1] = 1024; check(!ask(0, 6, false) && ask(1, 6, true), "another map size is always drawn"); wanted[1] = 2048;
    for (const uint32_t special : {0x100000u, 0x200000u, 0x400000u, 0x800000u}) check(ask(0, 7, true, special) && !ask(1, 7, false, special), "captures and mirrors are left alone", special);
    // From one number for both eyes to a number for every image, as 4.0 counts: the rule needs eight images to see that.
    for (uint32_t frame = 10; frame < 20; ++frame) ask(0, 2 * frame, true), ask(1, 2 * frame + 1, true);
    for (uint32_t frame = 20; frame < 200000; ++frame) {
        const bool a = (frame * 2654435761u >> 28) < 3, b = (frame * 40503u >> 7 & 15) < 3;
        const bool first_eye = ask(0, 2 * frame, a), second_eye = ask(1, 2 * frame + 1, b); // 4.0: a number for every eye image
        if (first_eye != a || second_eye != a) { check(false, "the eyes parted", frame); break; }
    }
    const auto s = sf::status();
    check(s["refused"] == 0 && s["layers"].size() == 1 && s["layers"][0]["layer"] == 5 && s["layers"][0]["made_wait"] > 10000, "counters");
    sf::hook = {};
    for (const bool renew : {false, true}) for (uint32_t eye : {0, 1}) check(ask(eye, 300000, renew) == renew, "the game's own code after the hook is gone");
    std::printf("shadow hook in the game's own code: both ways, every register, 200000 frames; %d failures\n", failed);
    return failed ? 1 : 0;
}
