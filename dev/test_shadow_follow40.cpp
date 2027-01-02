// Distant shadows in both eyes at once (WuWaShadowFollow40.hpp): the rule on made-up timers, and the places the hook
// reads against the 4.0 mapped image, taken from the game's own instructions. The capture stays outside the repo.
// This proves the rule and the places; only the game shows how the shadows look.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include "../mod/uevr/src/utility/WuWaShadowFollow40.hpp"

namespace sf = wuwa_shadow_follow;
using sf::Act;

// One eye's stored layers with the game's own rule: due after `every` frames or `far` metres, three layers a frame.
struct Eye {
    struct Layer { int age = 1000; double at = -1e9; uint32_t drawn = 0; };
    Layer layers[8]{};
    int budget{};
};
struct Outcome { uint64_t apart{}, drawn{}, oldest{}; };
// Flies both eyes at `speed` metres a frame; `skip` drops one eye's image now and then.
// Frame numbers as the game hands them out: one more for every eye image (4.0), or one for both (the scene frame
// rewound between the eyes; only then can the second eye also come first, `reversed`).
static Outcome fly(bool follow, double speed, bool shared, bool reversed, int skip, sf::Follower& f, bool parted = false) {
    constexpr int every[8]{0, 0, 2, 5, 6, 59, 139, 139};
    constexpr double far[8]{.5, 1.5, 5, 7, 9, 50, 50, 50};
    Eye eyes[2]{};
    if (parted) for (auto& l : eyes[1].layers) l = {40, -10, 0}; // the second eye's layers are already 40 frames old
    if (parted) for (auto& l : eyes[0].layers) l = {5, -1, 1};
    Outcome out{};
    uint32_t number = 0xffffff00; // runs over zero on the way
    for (uint32_t frame = 1; frame <= 6000; ++frame) {
        if (shared) ++number;
        for (int turn = 0; turn < 2; ++turn) {
            const int e = reversed ? 1 - turn : turn;
            if (skip && frame % skip == 0 && e == int(frame / skip % 2)) continue; // now one eye, now the other
            if (!shared) ++number;
            auto& eye = eyes[e];
            eye.budget = 3;
            for (uint32_t i = 0; i < 8; ++i) {
                auto& l = eye.layers[i];
                // The eyes sit 6.5 cm apart and the head turns, so each one measures its own distance.
                const double here = frame * speed + (e ? .065 : 0) * ((frame / 200) % 2 ? 1 : -1);
                bool renew = l.age >= every[i] || here - l.at > far[i];
                if (renew && eye.budget <= 0) renew = false;
                if (renew) --eye.budget;
                const Act act = f.decide({0x1000, 7, i, uint32_t(e), number, renew, false}, follow);
                if (act == Act::renew) renew = true;
                if (act == Act::wait) renew = false;
                if (renew) { l.age = 0; l.at = here; l.drawn = frame; ++out.drawn; } else ++l.age;
                out.oldest = l.age > int(out.oldest) ? l.age : out.oldest;
            }
        }
        if (frame > 300) for (int i = 0; i < 8; ++i) out.apart += eyes[0].layers[i].drawn != eyes[1].layers[i].drawn;
    }
    return out;
}

int main() {
    int failed = 0;
    const auto check = [&](bool ok, const char* name, uint32_t at = 0) { if (!ok) { std::printf("FAIL %s %x\n", name, at); ++failed; } };

    {   // One layer, step by step.
        sf::Follower f;
        const auto ask = [&](uint32_t eye, uint32_t frame, bool renew, bool follow = true, bool resized = false) {
            return f.decide({1, 2, 3, eye, frame, renew, resized}, follow); };
        check(ask(0, 1, true) == Act::keep, "the first eye always keeps the game's decision");
        check(ask(1, 1, false) == Act::renew, "the second eye renews with the first");
        check(ask(0, 2, false) == Act::keep && ask(1, 2, true) == Act::wait, "the second eye waits for the first");
        check(ask(0, 3, false) == Act::keep && ask(1, 3, true, true, true) == Act::keep, "a layer of another size is never kept");
        check(ask(0, 4, false) == Act::renew && ask(1, 4, false) == Act::renew, "out of step: both eyes draw the layer again");
        check(ask(0, 5, true) == Act::keep && ask(1, 5, true) == Act::keep, "both due: nothing to change");
        check(ask(0, 6, false) == Act::keep && ask(1, 6, true) == Act::wait, "in step again after a common renewal");
        check(ask(0, 7, true) == Act::keep, "the first eye renews, the second image is missing");
        check(ask(0, 8, false) == Act::keep && ask(1, 8, true) == Act::keep, "after a missing image the layers are apart, so no waiting");
        check(ask(0, 9, false) == Act::renew && ask(1, 9, true) == Act::keep, "the picture after that puts them in step");
        check(ask(1, 10, true) == Act::keep, "a lone second eye decides for itself");
        check(ask(1, 11, true) == Act::keep, "and again");
        check(ask(0, 12, false) == Act::keep && ask(1, 12, true) == Act::keep, "a lone renewal puts them apart");
        check(f.counts[3].pairs == 9 && f.counts[3].made_renew == 4 && f.counts[3].made_wait == 2, "counters of one layer");
        sf::Follower g; // game 4.0: every eye image has its own number
        const auto next = [&](uint32_t eye, uint32_t frame, bool renew) { return g.decide({1, 2, 3, eye, frame, renew, false}, true); };
        check(next(0, 20, true) == Act::keep && next(1, 21, false) == Act::renew, "one number more is the same picture");
        check(next(0, 22, false) == Act::keep && next(1, 23, true) == Act::wait, "and the next picture");
        check(next(0, 24, true) == Act::keep && next(0, 25, false) == Act::keep, "the second image is missing");
        check(next(1, 26, false) == Act::keep && next(1, 27, true) == Act::keep, "the first image is missing");
        check(next(0, 28, true) == Act::keep && next(1, 30, false) == Act::keep, "two numbers more is another picture");
        check(next(0, 40, true) == Act::keep && next(1, 40, false) == Act::renew, "one number for both eyes");
        check(next(0, 41, true) == Act::keep && next(1, 42, false) == Act::keep, "then one more is the next picture");
        for (uint32_t i = 0; i < 20; i += 2) { next(0, 50 + i, true); next(1, 51 + i, true); }
        check(next(0, 80, true) == Act::keep && next(1, 81, false) == Act::renew, "back to a number for every image, it pairs again");
        sf::Follower h; // several parted layers: one a picture, so that no picture has to draw them all
        for (uint32_t i = 0; i < 4; ++i) { h.decide({1, 2, i, 0, 1, false, false}, true); h.decide({1, 2, i, 1, 2, false, false}, true); }
        for (uint32_t turn = 0; turn < 5; ++turn) {
            uint32_t now = 0;
            for (uint32_t i = 0; i < 4; ++i) now += h.decide({1, 2, i, 0, 3 + 2 * turn, false, false}, true) == Act::renew;
            for (uint32_t i = 0; i < 4; ++i) h.decide({1, 2, i, 1, 4 + 2 * turn, false, false}, true);
            check(now == (turn < 4), "one parted layer a picture", turn);
        }
        sf::Follower lone; // only one eye is drawn (a flat screen): nothing extra
        for (uint32_t frame = 1; frame < 50; ++frame) check(lone.decide({1, 2, 3, 0, frame, frame % 9 == 0, false}, true) == Act::keep, "one eye alone is left alone", frame);
        sf::Follower off;
        check(off.decide({1, 2, 3, 0, 1, true, false}, false) == Act::keep && off.decide({1, 2, 3, 1, 1, false, false}, false) == Act::keep,
            "switched off, nothing changes");
        check(off.counts[3].differed == 1 && off.counts[3].apart == 1 && off.counts[3].made_renew == 0, "switched off, it still counts");
    }
    {   // Two lights, two scenes and all layers do not mix; old entries make room.
        sf::Follower f;
        for (uint64_t scene : {1, 2}) for (uint32_t light : {5, 6}) for (uint32_t layer = 0; layer < 10; ++layer)
            f.decide({scene, light, layer, 0, 1, (scene + light + layer) % 2 == 0, false}, true);
        bool right = true;
        for (uint64_t scene : {1, 2}) for (uint32_t light : {5, 6}) for (uint32_t layer = 0; layer < 10; ++layer)
            right &= f.decide({scene, light, layer, 1, 1, false, false}, true) == ((scene + light + layer) % 2 == 0 ? Act::renew : Act::keep);
        check(right, "lights, scenes and layers mixed up");
        for (uint32_t light = 0; light < 500; ++light) { f.decide({9, light, 0, 0, 2, true, false}, true); check(f.decide({9, light, 0, 1, 2, false, false}, true) == Act::renew, "many lights", light); }
    }
    for (const double speed : {0.0, 0.02, 0.2, 0.67, 1.5}) for (const auto [shared, reversed] : {std::pair{false, false}, {true, false}, {true, true}}) {
        sf::Follower a, b, c;
        const auto before = fly(false, speed, shared, reversed, 0, a), after = fly(true, speed, shared, reversed, 0, b), gaps = fly(true, speed, shared, reversed, 97, c);
        check(after.apart == 0, "the eyes' layers date from the same frame", uint32_t(speed * 100));
        check(after.oldest <= before.oldest + 1, "no layer gets older than the game lets it", uint32_t(speed * 100));
        check(after.drawn <= before.drawn * 11 / 10, "not more than a tenth more layers drawn", uint32_t(speed * 100));
        check(gaps.apart * 20 < 5700 * 8, "missing images only part the eyes for a moment", uint32_t(speed * 100));
        if (speed > 1) check(before.apart > 5000, "without the rule fast flight parts the eyes", uint32_t(before.apart));
        sf::Follower d, e;
        const auto never = fly(false, speed, shared, reversed, 0, d, true), soon = fly(true, speed, shared, reversed, 0, e, true);
        check(never.apart > 5000, "without the rule parted eyes stay parted", uint32_t(speed * 100));
        check(soon.apart == 0, "parted eyes find together within 300 frames", uint32_t(speed * 100));
        if (!shared) std::printf("  parted at the start: %llu -> %llu\n", (unsigned long long)never.apart, (unsigned long long)soon.apart);
        if (!shared) std::printf("  %.2f m a frame: layers apart %llu -> %llu of 45600, drawn %llu -> %llu; with missing images %llu\n", speed, (unsigned long long)before.apart,
            (unsigned long long)after.apart, (unsigned long long)before.drawn, (unsigned long long)after.drawn, (unsigned long long)gaps.apart);
    }

    for (const uint32_t other : {0x6ace6377u, 0x6ae17e03u, 0x6b203accu}) check(!sf::Build{other}.family(), "another build must not count as 4.0", other);
    const sf::Build build{wuwa_build_40::timestamp};
    check(!sf::locate(build, [](uint32_t, std::span<uint8_t>) { return false; }), "unreadable code must refuse");
    std::ifstream in("../data/game-4.0/client-6b203acb-kuro.bin", std::ios::binary);
    if (!in) { std::printf("SKIP real capture (not available); %d failures\n", failed); return failed ? 1 : 0; }
    std::vector<uint8_t> image{std::istreambuf_iterator<char>(in), {}};
    const auto read = [&](uint32_t rva, std::span<uint8_t> out) {
        if (uint64_t(rva) + out.size() > image.size()) return false;
        std::memcpy(out.data(), image.data() + rva, out.size()); return true;
    };
    const auto is = [&](uint32_t rva, std::initializer_list<uint8_t> want, const char* name) { check(std::equal(want.begin(), want.end(), image.begin() + rva), name, rva); };
    check(sf::locate(build, read) == sf::site, "the reviewed code must match the capture");
    check(!sf::locate(sf::Build{0x6ae17e03}, read), "another build must not use the 4.0 address");
    for (const auto& r : sf::ranges) for (const uint32_t at : {0u, r.size / 2, r.size - 1}) {
        image[r.rva + at] ^= 1; check(!sf::locate(build, read), "a changed byte must refuse", r.rva + at); image[r.rva + at] ^= 1;
    }
    is(sf::site, {0x80, 0x39, 0x00, 0x0f, 0x84}, "cmp byte [rcx],0; je at the hook");
    // The second half of the fix, r.Shadow.EnableCSMStable 0: the game skips the centres it keeps for both eyes.
    is(0x558f499, {0x83, 0x3d, 0xec, 0x09, 0x82, 0x04, 0x00, 0x0f, 0x8e, 0x99, 0x03, 0, 0}, "cmp [EnableCSMStable],0; jle past the kept centres");
    float slack; std::memcpy(&slack, image.data() + 0x9dafe90, 4);
    check(slack == .06f, "a kept centre may be off by 6 % of the radius");
    is(0x466691b, {0x48, 0x8d, 0x8f, 0x70, 0x03, 0, 0}, "rcx = layer +0x370 when it is kept");
    is(0x4666927, {0x48, 0x8d, 0x8f, 0x70, 0x03, 0, 0}, "rcx = layer +0x370 when it is renewed");
    is(0x46668ec, {0x8b, 0x03, 0x39, 0x87, 0x10, 0x04, 0, 0}, "mov eax,[rbx]; cmp [layer+0x410],eax");
    is(0x46668f6, {0x8b, 0x43, 0x04, 0x39, 0x87, 0x14, 0x04, 0, 0}, "the second half of the size");
    is(0x4666429, {0x45, 0x8b, 0x87, 0xec, 0x02, 0, 0}, "mov r8d,[view+0x2ec]");
    is(0x4666433, {0x41, 0xc1, 0xe0, 0x18, 0x83, 0xe1, 0x0f}, "the eye sits above bit 24, the layer in the low four bits");
    is(0x4666445, {0x44, 0x89, 0x44, 0x24, uint8_t(sf::stack_key)}, "the key on the stack");
    for (const auto [at, bit] : {std::pair{0x466644cu, 0x17}, {0x4666460u, 0x16}, {0x4666474u, 0x15}, {0x466648bu, 0x14}}) {
        is(at, {0x41, 0x0f, 0xba, 0xe8, uint8_t(bit)}, "a mark of a special view"); check(sf::key_special >> bit & 1, "special view not left out", at);
    }
    is(0x46663a3, {0x4c, 0x63, 0x53, 0x40, 0x44, 0x89, 0x54, 0x24, uint8_t(sf::stack_light)}, "the light's number on the stack");
    is(0x46662ec, {0x48, 0x89, 0x4c, 0x24, uint8_t(sf::stack_scene)}, "the scene on the stack");
    is(0x558f63c, {0x48, 0x8b, 0x03, 0x8b, 0x48, uint8_t(sf::family_frame)}, "view -> family -> frame number");
    std::printf("4.0 shadows in step: rule, exact code, refusals, every place read; %d failures\n", failed);
    return failed ? 1 : 0;
}
