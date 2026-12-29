// The reviewed UI port against the actual 4.0 mapped image, plus refusal cases (see test_lgui38.cpp).
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include "../mod/uevr/src/utility/WuWaLgui40.hpp"
#include "../mod/uevr/src/utility/WuWaLguiCompatibility.hpp"

namespace ui = wuwa_lgui_40;
namespace source = wuwa_lgui_redirect::compatibility;
int main() {
    int failed = 0;
    const auto check = [&](bool ok, const char* name, uint32_t at = 0) {
        if (!ok) { std::printf("FAIL %s %x\n", name, at); ++failed; }
    };
    const auto unreadable = [](uint32_t, std::span<uint8_t>) { return false; };
    const auto& first = ui::ranges.front();
    for (const uint32_t other : {0x6ace6377u, 0x6ae17e03u, 0x6b203accu}) {
        check(!ui::check(other, first.reference, first.reference_size, first.reference_hash, unreadable), "another build must keep its own checker", other);
        check(!ui::address(other, first.reference), "another build must keep its own addresses", other);
    }
    check(ui::check(ui::timestamp, first.reference, first.reference_size, first.reference_hash, unreadable) == false, "unreadable code must refuse");
    check(ui::check(ui::timestamp, 0x4116a70, 0x41, 0, unreadable) == false, "the unreviewed world-label route must refuse");

    std::ifstream in(std::filesystem::path{"../data/game-4.0/client-6b203acb-kuro.bin"}, std::ios::binary);
    if (!in) { std::printf("SKIP real capture (not available); %d failures\n", failed); return failed ? 1 : 0; }
    std::vector<uint8_t> image{std::istreambuf_iterator<char>(in), {}};
    const auto read = [&](uint32_t rva, std::span<uint8_t> out) {
        if (uint64_t(rva) + out.size() > image.size()) return false;
        std::memcpy(out.data(), image.data() + rva, out.size()); return true;
    };
    const auto at = [&]<class T>(uint32_t rva, T value) { std::memcpy(&value, image.data() + rva, sizeof(value)); return value; };
    // Every range the three routes ask for, exactly as the source asks: this is the in-game gate.
    size_t asked{};
    const auto route = [&](const auto& ranges) {
        for (const auto& r : ranges) {
            ++asked;
            check(ui::check(ui::timestamp, uint32_t(r.rva), uint32_t(r.size), r.fingerprint, read) == true, "a requested range must pass", uint32_t(r.rva));
        }
    };
    route(source::code_ranges); route(source::menu_code_ranges); route(source::viewport_code_ranges);
    check(asked == ui::ranges.size(), "the table must hold exactly the requested ranges");
    for (const auto& r : ui::ranges) {
        check(ui::check(ui::timestamp, r.reference, r.reference_size, r.reference_hash ^ 1, read) == false, "changed source contract must refuse", r.reference);
        image[r.live + r.size - 1] ^= 1;
        check(ui::check(ui::timestamp, r.reference, r.reference_size, r.reference_hash, read) == false, "changed code byte must refuse", r.reference);
        image[r.live + r.size - 1] ^= 1;
    }
    constexpr uint64_t base = 0x140000000ULL;
    const auto live = [](uint32_t reference) { return ui::address(ui::timestamp, reference).value_or(0); };
    // Menu pass: vtable -> thunk (skips the pass object's own 0x110 bytes) -> the reviewed body.
    const auto thunk = live(0x410bfc0);
    check(at(live(0x7feada8) + 8, uint64_t{}) == base + thunk, "menu vtable must hold the reviewed thunk");
    check(at(thunk + 3, uint32_t{}) == 0x110 && thunk + 12 + at(thunk + 8, int32_t{}) == live(0x41023b0), "menu thunk must jump to the reviewed body");
    // Pooled texture reference counting, the slots the redirect calls.
    check(at(live(0x80b77c0) + 0x38, uint64_t{}) == base + live(0x48492d0), "pooled AddRef slot");
    check(at(live(0x80b77c0) + 0x40, uint64_t{}) == base + live(0x485c850), "pooled Release slot");
    // The graph texture constructor loads the graph vtable at +0x33 (lea reg, [rip + disp]).
    const auto lea = live(0xf09af0) + 0x33;
    check(lea + 7 + at(lea + 3, int32_t{}) == live(0x7d81640), "graph texture vtable");
    // Each viewport hook sits right after a call, inside its function, at the same place as on 3.7.
    for (const auto& [site, function] : {std::pair{0xc63d49u, 0xc63c50u}, {0xc66d81u, 0xc66cc0u}, {0xc66e86u, 0xc66dc0u}, {0xc94863u, 0xc946a0u}, {0xc94d2eu, 0xc94b80u}, {0xd58b15u, 0xd58a50u}})
        check(live(site) - live(function) == site - function, "viewport site offset", site);
    // The moved view fields, read from the setup body that walks the views.
    const auto setup = live(0x4118160);
    const auto operand = [&](uint32_t offset, std::initializer_list<uint8_t> opcode) {
        check(std::equal(opcode.begin(), opcode.end(), image.data() + setup + offset), "setup instruction", offset);
        return at(setup + offset + uint32_t(opcode.size()), uint32_t{});
    };
    check(operand(0x3b, {0x39, 0xb9}) == ui::layout.renderer_count, "renderer view count");
    check(operand(0x51, {0x49, 0x8b, 0x9e}) == ui::layout.renderer_views, "renderer views");
    check(operand(0x5b, {0x83, 0xbb}) == ui::layout.early_counts + 2 * 4, "early counts");
    check(operand(0x70, {0x83, 0xbb}) == ui::layout.dispatch_counts + 2 * 0x320, "dispatch counts");
    check(operand(0x7b, {0x48, 0x81, 0xc6}) == ui::layout.view_stride, "view stride");
    check(operand(0x392, {0x8b, 0x86}) == ui::layout.render_rect, "render rectangle");
    check(operand(0x48f, {0x44, 0x38, 0xa6}) == ui::layout.depth_flag, "depth flag");
    std::printf("4.0 UI: %zu ranges, refusal, vtable, hook-site and layout checks; %d failures\n", asked, failed);
    return failed ? 1 : 0;
}
