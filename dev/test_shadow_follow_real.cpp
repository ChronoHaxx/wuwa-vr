// A small stand-in for the game: its own shadow decision (0x4666260, with everything it calls) runs here from the 4.0
// mapped image, outside the game, and two eyes fly past it the way the mod submits them: each eye a family of its own.
// Real: the decision, the store it builds, the intervals, distances and budget (the values the game had in memory), and
// the hook of WuWaShadowFollow.hpp. Ours: the flight, the allocator and four C functions. No picture is drawn, so this
// shows when each eye draws a layer again, not what the shadows look like. The capture stays outside the repo.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <Windows.h>
#include <algorithm>
#include <malloc.h>
#include <memory>
#include <safetyhook.hpp>
#include "../mod/uevr/src/utility/WuWaShadowFollow.hpp"

namespace sf = wuwa_shadow_follow;
static uint8_t* image;
constexpr size_t image_size = 193327104;

// The game's allocator object, as far as this code uses it (slots by offset / 8).
static void* give(void*, size_t size, uint32_t) { return size ? _aligned_malloc(size, 16) : nullptr; }
static void* regive(void*, void* old, size_t size, uint32_t) {
    if (!size) { _aligned_free(old); return nullptr; }
    return _aligned_realloc(old, size, 16);
}
static void take(void*, void* old) { _aligned_free(old); }
static size_t quantize(void*, size_t size, uint32_t) { return size; }
static void unknown() { std::printf("FAIL the allocator was asked for something this test does not know\n"); std::fflush(stdout); ExitProcess(1); }
static void* slots[32];
static void** allocator = slots;
static LONG CALLBACK crashed(EXCEPTION_POINTERS* e) {
    const auto at = reinterpret_cast<uint8_t*>(e->ExceptionRecord->ExceptionAddress);
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    std::printf("FAIL access violation at image +%llx, address %llx\n", (unsigned long long)(at - image), (unsigned long long)e->ExceptionRecord->ExceptionInformation[1]);
    std::fflush(stdout);
    ExitProcess(1);
}
template<class T> static T& at(void* p, size_t offset) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(p) + offset); }

using Decide = void (*)(void* view, void* light, int* size, void* settings, float distance, void* scene, int* mode, int* rects,
    uint32_t* used, uint8_t force, void* casters);

struct Game {
    alignas(16) uint8_t scene[0x8000]{}, light[0x100]{}, proxy[0x400]{}, views[2][0x1800]{}, families[2][0x100]{}, settings[0x400]{};
    uint64_t casters[2]{};
    int size[2]{2048, 2048};
    Game() {
        at<int>(scene, 0x6230 + 0x2c) = 128; // an empty map, as the engine makes one
        at<int>(scene, 0x6230 + 0x30) = -1;
        at<void*>(light, 0x38) = proxy;
        at<int>(light, 0x40) = 77;
        for (int e : {0, 1}) { at<void*>(views[e], 0) = families[e]; at<int>(views[e], 0x2ec) = e; }
    }
    uint8_t* stored(uint32_t key) { // the layer the game's code keeps for this eye
        auto* lights = at<uint8_t*>(scene, 0x6230);
        if (!lights) return nullptr;
        auto* map = lights + 8;
        for (int i = 0; i < at<int>(map, 8); ++i) if (auto* l = at<uint8_t*>(map, 0) + 0x450 * size_t(i); at<uint32_t>(l, 0) == key) return l + 0x10;
        return nullptr;
    }
    // One layer of one eye; true when the game's code says it is drawn again.
    bool ask(int eye, int layer, uint32_t frame, float x_cm, uint32_t* used) {
        at<uint32_t>(families[eye], 0x6c) = frame;
        at<float>(settings, 0) = x_cm;
        at<int>(settings, 0x294) = layer;
        int mode[2]{3, 3}, rects[2]{3, 3};
        reinterpret_cast<Decide>(image + 0x4666260)(views[eye], light, size, settings, 20000.f, scene, mode, rects, used, 0, casters);
        return at<int>(stored(uint32_t(eye) << 24 | layer), 0x380) == 0;
    }
};
struct Outcome { uint64_t apart{}, drawn{}, asked{}; int oldest{}, longest{}; };

// `number`: one more for every eye image, as 4.0 counts. `skip`: now and then one eye's image is missing.
static Outcome fly(double metres, int skip, uint32_t frames = 6000, int jolt = 0) {
    auto game = std::make_unique<Game>();
    Outcome out{};
    uint32_t number = 0xffffff00, drawn[2][8]{};
    int run[8]{};
    for (uint32_t frame = 1; frame <= frames; ++frame) {
        for (int e = 0; e < 2; ++e) {
            if (skip && frame % skip == 0 && e == int(frame / skip % 2)) continue;
            if (jolt && frame < 200 && frame % jolt == 0 && e) continue; // a rough start: the eyes begin out of step
            ++number;
            uint32_t used = 0; // each eye is its own family, so each has its own budget
            const double here = frame * metres + (e ? .065 : 0) * ((frame / 200) % 2 ? 1 : -1);
            for (int i = 0; i < 8; ++i) if (game->ask(e, i, number, float(here * 100), &used)) { drawn[e][i] = frame; ++out.drawn; }
        }
        if (frame <= 300) continue;
        for (int i = 0; i < 8; ++i) {
            ++out.asked;
            const bool apart = drawn[0][i] != drawn[1][i];
            out.apart += apart;
            run[i] = apart ? run[i] + 1 : 0;
            out.longest = (std::max)(out.longest, run[i]);
            out.oldest = (std::max)(out.oldest, int(frame - (std::min)(drawn[0][i], drawn[1][i])));
        }
    }
    return out;
}

int main() {
    int failed = 0;
    const auto check = [&](bool ok, const char* name, double at = 0) { if (!ok) { std::printf("FAIL %s %g\n", name, at); ++failed; } };
    std::ifstream in("../data/game-4.0/client-6b203acb-kuro.bin", std::ios::binary);
    if (!in) { std::printf("SKIP real capture (not available)\n"); return 0; }
    image = static_cast<uint8_t*>(VirtualAlloc(nullptr, image_size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!image || !in.read(reinterpret_cast<char*>(image), image_size)) { std::printf("FAIL the image could not be loaded\n"); return 1; }
    AddVectoredExceptionHandler(1, crashed);
    for (auto& s : slots) s = reinterpret_cast<void*>(&unknown);
    slots[2] = reinterpret_cast<void*>(&give); slots[4] = reinterpret_cast<void*>(&regive);
    slots[6] = reinterpret_cast<void*>(&take); slots[7] = reinterpret_cast<void*>(&quantize);
    at<void*>(image, 0xa2acdb8) = &allocator;
    at<void*>(image, 0x7ab1838) = reinterpret_cast<void*>(&memcpy);
    at<void*>(image, 0x7ab1860) = reinterpret_cast<void*>(&memcmp);
    at<void*>(image, 0x7ab1868) = reinterpret_cast<void*>(&memmove);
    at<void*>(image, 0x7ab1870) = reinterpret_cast<void*>(&memset);
    static int cache_mode[2]{3, 3}; // the setting's object lay in the game's heap; 3 is what the running game reads
    at<void*>(image, 0xa45f9e0) = cache_mode;
    const int* every = &at<int>(image, 0x9d68f08);
    const float* far_cm = &at<float>(image, 0x9d68f78);
    std::printf("the game's own values: every %d %d %d %d %d %d %d %d frames, or %g %g %g %g %g %g %g %g m, %d a frame\n", every[0], every[1], every[2], every[3], every[4], every[5], every[6], every[7],
        far_cm[0] / 100, far_cm[1] / 100, far_cm[2] / 100, far_cm[3] / 100, far_cm[4] / 100, far_cm[5] / 100, far_cm[6] / 100, far_cm[7] / 100, at<int>(image, 0x9d68d80));

    auto created = safetyhook::MidHook::create(image + sf::site, &sf::callback);
    if (!created) { std::printf("FAIL the hook could not be made\n"); return 1; }
    sf::hook = std::move(*created);
    struct Flight { const char* name; double metres; int skip, jolt; };
    for (const bool world : {false, true}) {
    if (world) { // the capture was taken on the title screen; these are the intervals read in the open world (31 Dec)
        constexpr int open_world[10]{1, 4, 6, 8, 12, 58, 138, 138, 138, 138};
        std::memcpy(&at<int>(image, 0x9d68f08), open_world, sizeof(open_world));
        std::printf("the open world's intervals: every 1 4 6 8 12 58 138 138 frames\n");
    }
    for (const auto& f : {Flight{"standing", 0, 0, 0}, {"walking", .02, 0, 0}, {"running", .2, 0, 0}, {"mechsuit", .67, 0, 0}, {"very fast", 1.5, 0, 0},
                          {"walking, rough start", .02, 0, 7}, {"mechsuit, rough start", .67, 0, 7}, {"very fast, rough start", 1.5, 0, 7},
                          {"mechsuit, missing images", .67, 97, 0}, {"very fast, missing images", 1.5, 97, 0}}) {
        sf::stereo_on = false; sf::follow_on = false; sf::follower = {};
        const auto before = fly(f.metres, f.skip, 6000, f.jolt);
        sf::stereo_on = true; sf::follow_on = true; sf::follower = {};
        const auto after = fly(f.metres, f.skip, 6000, f.jolt);
        std::printf("  %-26s out of step %5.1f %% -> %4.1f %%, longest %4d -> %3d frames, layers drawn %llu -> %llu\n", f.name, 100. * before.apart / before.asked, 100. * after.apart / after.asked,
            before.longest, after.longest, (unsigned long long)before.drawn, (unsigned long long)after.drawn);
        if (f.jolt || f.skip || (f.metres > 1 && !world)) check(before.apart * 10 > before.asked, "the fault must show without the fix", f.metres);
        if (!f.skip) check(after.apart == 0, "the eyes are out of step with the fix", f.metres);
        else check(after.longest <= 6, "missing images part the eyes for longer than a moment", after.longest);
        check(after.drawn <= before.drawn * 102 / 100, "the fix draws more layers", f.metres);
        check(after.oldest <= before.oldest + 3, "a layer gets older than the game lets it", f.metres);
    }
    }
    check(sf::refused == 0, "refused calls");
    sf::hook = {};
    std::printf("the game's own shadow decision, run outside the game; %d failures\n", failed);
    return failed ? 1 : 0;
}
