#pragma once
#include "WuWaCodeCompatibility.hpp"
#include "WuWaLguiProbe.hpp"
#include "WuWaSelfPort.hpp"
#include "WuWaRender38.hpp"
#include "WuWaRender40.hpp"

namespace wuwa_code_check {
namespace memory = wuwa_lgui_probe::detail;
namespace contract = wuwa_code_compatibility;
inline uintptr_t verify(const char* route, std::span<const contract::Range> ranges) {
    const auto module = GetModuleHandleW(nullptr);
    const auto base = reinterpret_cast<uintptr_t>(module);
    memory::require(module && !_wcsicmp(memory::module_path(module).filename().c_str(), L"Client-Win64-Shipping.exe"),
        "Stereo code check refused: unexpected executable name");
    IMAGE_DOS_HEADER dos{}; IMAGE_NT_HEADERS64 nt{};
    memory::require(memory::read(base, dos) && dos.e_magic == IMAGE_DOS_SIGNATURE &&
        dos.e_lfanew >= sizeof(dos) && dos.e_lfanew <= 0x100000 &&
        memory::read_field(base, dos.e_lfanew, nt) && nt.Signature == IMAGE_NT_SIGNATURE,
        "Stereo code check refused: invalid executable PE headers");
    const contract::Identity identity{nt.FileHeader.Machine, nt.OptionalHeader.Magic,
        nt.FileHeader.TimeDateStamp, nt.OptionalHeader.SizeOfImage};
    const auto result = contract::verify(identity, ranges, [=](uint32_t rva, std::span<uint8_t> bytes) {
        return base <= UINTPTR_MAX - identity.size &&
            memory::executable_site(base + rva, bytes.size(), module) &&
            memory::guarded_copy(bytes.data(), reinterpret_cast<const void*>(base + rva), bytes.size());
    });
    if (!result) {
        constexpr std::array<const char*, 8> reasons{
            "none", "machine", "PE format", "timestamp", "image size", "out-of-image range", "unreadable code", "code hash"};
        throw std::runtime_error(fmt::format(
            "{} refused: {} rva={:x} expected={:x} actual={:x}; image_size={:x} timestamp={:x}",
            route, reasons.at(size_t(result.failure)), result.rva, result.expected, result.actual, identity.size, identity.timestamp));
    }
    spdlog::info("[WuWaStereoCode] route={} verified_ranges={} image_size={:x} timestamp={:x}",
        route, ranges.size(), identity.size, identity.timestamp);
    return base;
}

// The live address of a reference-build RVA: the reviewed 4.0 or 3.8 table first (WuWaRender40.hpp,
// WuWaRender38.hpp), then the self-port. Routes verified with verify_portable take their hook addresses from here.
inline uintptr_t live_address(uint32_t reference) {
    const auto& live = wuwa_self_port::live();
    const auto& build_40 = wuwa_self_port::build40();
    if (const auto rva = wuwa_render_40::address(build_40, reference)) return live.base + *rva;
    if (build_40.family() && wuwa_render_40::listed(reference))
        throw std::runtime_error(fmt::format("game build {:x} (4.0) has no match for reviewed site {:x}", live.timestamp, reference));
    const auto& build = wuwa_self_port::build38();
    if (const auto rva = wuwa_render_38::address(build, reference)) return live.base + *rva;
    if (build.family() && wuwa_render_38::listed(reference))
        throw std::runtime_error(fmt::format("game build {:x} (3.8) has no match for reviewed site {:x}", live.timestamp, reference));
    return wuwa_self_port::at(reference);
}

// verify() for routes that take every address from wuwa_self_port::at()/find(): on the reference
// build the raw hashes must match as before; on a self-ported build each range must have been
// found and be unchanged apart from moved call/jump targets and RIP displacements. On 3.8 a range
// listed in WuWaRender38.hpp must match its reviewed live bytes instead (exactly on the reviewed build,
// unchanged apart from moved targets on another 3.8 build); same for 4.0 and WuWaRender40.hpp.
inline void verify_portable(const char* route, std::span<const contract::Range> ranges) {
    const auto& live = wuwa_self_port::live();
    if (live.state == wuwa_self_port::State::reference) { (void)verify(route, ranges); return; }
    const auto& build_40 = wuwa_self_port::build40();
    const auto& build = wuwa_self_port::build38();
    if (live.state != wuwa_self_port::State::moved && !build.family() && !build_40.family())
        throw std::runtime_error(fmt::format("{} refused: game build {:x} is not supported ({})", route, live.timestamp, live.reason));
    const auto module = GetModuleHandleW(nullptr);
    size_t reviewed{}, reviewed_40{};
    const auto read = [&](uint32_t rva, std::span<uint8_t> bytes) {
        return uint64_t(rva) + bytes.size() <= live.image_size &&
            memory::executable_site(live.base + rva, bytes.size(), module) &&
            memory::guarded_copy(bytes.data(), reinterpret_cast<const void*>(live.base + rva), bytes.size());
    };
    for (const auto& range : ranges) {
        if (const auto approved = wuwa_render_40::check(build_40, range.rva, range.size, range.hash, read)) {
            if (!*approved)
                throw std::runtime_error(fmt::format("{} refused: reviewed 4.0 range {:x} does not match game build {:x}",
                    route, range.rva, live.timestamp));
            ++reviewed_40;
            continue;
        }
        const auto approved = wuwa_render_38::check(build, range.rva, range.size, range.hash, read);
        if (approved) {
            if (!*approved)
                throw std::runtime_error(fmt::format("{} refused: reviewed 3.8 range {:x}+{:x} does not match game build {:x}",
                    route, range.rva, range.size, live.timestamp));
            ++reviewed;
            continue;
        }
        if (!wuwa_self_port::range_matches(range)) {
            const auto found = wuwa_self_port::find_rva(range.rva);
            throw std::runtime_error(fmt::format("{} refused: code range {:x}+{:x} {} in game build {:x}", route, range.rva,
                range.size, found ? fmt::format("changed at {:x}", *found) : std::string{"not found"}, live.timestamp));
        }
    }
    spdlog::info("[WuWaStereoCode] route={} verified_ranges={} image_size={:x} timestamp={:x} self_ported_from={:x} reviewed_3_8={}{}{}",
        route, ranges.size(), live.image_size, live.timestamp, wuwa_self_port::table::reference_timestamp, reviewed,
        build.sibling() ? " (another 3.8 build, through the 3.8 self-port)" : "",
        reviewed_40 ? fmt::format(" reviewed_4_0={}{}", reviewed_40,
            build_40.sibling() ? " (another 4.0 build, through the 4.0 self-port)" : "") : std::string{});
}
} // namespace wuwa_code_check
