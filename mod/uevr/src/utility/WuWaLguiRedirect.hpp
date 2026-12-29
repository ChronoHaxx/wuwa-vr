#pragma once

// Opt-in experiment pinned to the inspected September 8 WuWa code. See
// _docs/lgui-external-texture-route-2026-09-19.md in the parent project.
// Uses the game's external-texture registration, not copied graph objects.
#include "WuWaLguiRoute.hpp"
#include "WuWaLguiCompatibility.hpp"
#include "WuWaLguiViewport.hpp"
#include "WuWaLguiTargetPolicy.hpp"
#include "WuWaStage0Payload.hpp"
#include "WuWaWorldLabelStereo.hpp"
#include "WuWaMenuSignals.hpp"
#include "WuWaMotionTrace.hpp"
#include "WuWaSelfPort.hpp"
#include "WuWaLgui38.hpp"
#include "WuWaLgui40.hpp"
#include "Logging.hpp"
#include <cmath>
#include <intrin.h>

namespace wuwa_lgui_redirect {
namespace checked = wuwa_lgui_probe::detail;
using Provider = wuwa_lgui_route::Provider;
enum class Mode { register_only, redirect };
enum class ViewContext : size_t { hud, tonemap, capture, count };

constexpr uintptr_t setup_rva = 0x4118160;
constexpr uintptr_t pass_rva = 0x40f7df0;
constexpr uintptr_t menu_setup_rva = 0x4116550;
constexpr uintptr_t menu_pass_rva = 0x40f7ec0;
constexpr uintptr_t wrap_rva = 0x484dd50;
constexpr uintptr_t register_rva = 0x4827570;
constexpr uintptr_t graph_vtable_rva = 0x7d81640;
constexpr uintptr_t pooled_vtable_rva = 0x80b77c0;
constexpr uintptr_t release_rva = 0x485c850;
constexpr uintptr_t addref_rva = 0x48492d0;
constexpr std::array<std::array<uint8_t, 32>, 4> signatures{{
    {0x4c,0x8b,0xdc,0x4d,0x89,0x4b,0x20,0x4d,0x89,0x43,0x18,0x55,0x41,0x55,0x41,0x56,0x49,0x8d,0xab,0x68,0xfe,0xff,0xff,0x48,0x81,0xec,0x80,0x02,0x00,0x00,0x48,0x8b},
    {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xec,0x30,0x41,0x0f,0xb7,0xd9,0x4c,0x89,0x44,0x24,0x20,0x48,0x8b,0xfa,0x48,0x8b,0xf1,0xe8,0x6d},
    {0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x55,0x57,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x8b,0xec,0x48,0x81,0xec,0x80,0x00,0x00,0x00,0x48,0x8b,0x02,0x48},
    {0x40,0x53,0x55,0x57,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x81,0xec,0xc8,0x00,0x00,0x00,0x48,0x8b,0x05,0x60,0xd3,0xdc,0x04,0x48,0x33,0xc4,0x48,0x89,0x84,0x24,0xb0}
}};

// Hidden return storage, bare FRHITexture*, persistent name. The wrapped target
// owns RHI references; RegisterExternalTexture retains it for graph execution.
using Wrap = uintptr_t* (*)(uintptr_t*, uintptr_t, const wchar_t*);
using Register = uintptr_t (*)(uintptr_t, const uintptr_t*, const wchar_t*, uint8_t, uint8_t);
using Release = uint32_t (*)(uintptr_t);
inline constexpr wchar_t target_name[] = L"UEVR.WuWaLGUI";

struct State {
    std::mutex administration;
    SRWLOCK callbacks = SRWLOCK_INIT;
    std::atomic<bool> active{false};
    bool attempted{};
    Mode mode{Mode::register_only};
    uintptr_t base{};
    // The pinned sites in the running build (WuWaSelfPort.hpp), resolved once before any hook.
    struct Live {
        uintptr_t setup{}, pass{}, menu_setup{}, menu_pass{}, wrap{}, registration{};
        uintptr_t graph_vtable{}, pooled_vtable{}, release{}, addref{}, world_caller{};
    } live{};
    Provider provider{};
    safetyhook::InlineHook setup{};
    safetyhook::MidHook pass{};
    safetyhook::InlineHook menu_setup{};
    safetyhook::MidHook menu_pass{};
    safetyhook::MidHook stage0_construct{}, stage0_dispatch{};
    safetyhook::InlineHook world_setup{};
    std::array<safetyhook::MidHook, 5> viewport{};
    std::atomic<uint64_t> world_calls{}, world_prepared{}, world_layout_skips{}, world_guard_skips{};
    std::atomic<uint64_t> world_caller_skips{}, world_disabled_skips{}, world_mode_skips{}, world_samples{};
    std::array<std::atomic<uint64_t>,16> next_stage0_sample{};
    std::atomic<bool> menu_ready{false};
    std::atomic<uint64_t> calls{}, no_target{}, foreign_color{}, depth_bound{},
        registered{}, redirected{}, fitted{}, capture_suppressed{}, capture_pending{}, invalid{}, callback_errors{};
    std::atomic<uint64_t> menu_candidates{}, menu_redirected{}, menu_fitted{};
    std::atomic<uint64_t> menu_capture_suppressed{}, menu_capture_pending{}, menu_eye_unknown{};
    std::atomic<uintptr_t> main_family_target{}, capture_family_target{}; // NSF eyes' FRenderTarget
    std::atomic<uint64_t> stage3_calls{}, stage3_redirected{}, stage3_fitted{}, stage3_empty{}, stage3_samples{};
    std::atomic<uint64_t> stage3_capture_suppressed{}, stage3_capture_pending{};
    struct MenuObservation {
        RejectedDescription target{};
        uint8_t depth{}, constrained{};
        bool populated{};
    };
    std::mutex menu_observations_mutex;
    std::array<MenuObservation, 16> menu_observations{};
    size_t menu_observation_count{};
    std::array<std::atomic<uint64_t>, size_t(ViewContext::count) * 8 * 64> menu_stage_samples{};
    std::array<std::atomic<uint64_t>, size_t(ViewContext::count)> next_stage_sample{};
    std::atomic<uint64_t> invalid_graph{}, invalid_view{}, invalid_wrap{}, invalid_release{},
        invalid_registration{}, invalid_pass_storage{}, invalid_pass_rect{}, invalid_pass_write{};
    std::array<std::atomic<uint64_t>, static_cast<size_t>(GraphStatus::count)> graph_rejections{};
    std::atomic<uintptr_t> last_source{}, last_ui{}, last_graph{}, last_capture{}, last_fitted_ui{};
    uint64_t last_summary{};
    // Distinct rejected colour targets (reason + debug name + extent), bounded.
    struct RejectedTarget { RejectedDescription description{}; uint64_t count{}; uint64_t logged{}; std::string text{}; };
    std::mutex rejected_mutex;
    std::array<RejectedTarget, 24> rejected_targets{};
    size_t rejected_target_count{};
};

// Retain hooks, trampoline tails, and a module reference until process exit.
// disable() is not a guarantee that no thread is still leaving a hook stub.
inline State& state() { static auto* value = new State{}; return *value; }

inline void record_invalid(State& s, std::atomic<uint64_t>& reason) noexcept {
    ++reason;
    ++s.invalid;
}

// Exact 3.8 UI ranges and layout coexist with the unchanged 3.7/self-port path. Another 3.8
// build uses the same reviewed ranges through the 3.8 self-port (wuwa_self_port::build38()).
// Game 4.0 has its own reviewed table (WuWaLgui40.hpp), and its own self-port for other 4.0 builds (build40()).
inline bool ui_reviewed_40() { return wuwa_self_port::build40().family(); }
inline const wuwa_lgui_38::Layout& ui_layout() {
    if (ui_reviewed_40()) return wuwa_lgui_40::layout;
    return wuwa_lgui_38::layout(wuwa_self_port::build38());
}
inline uintptr_t ui_address(uint32_t reference) {
    const auto& live = wuwa_self_port::live();
    const auto& build_40 = wuwa_self_port::build40();
    if (const auto rva = wuwa_lgui_40::address(build_40, reference)) return live.base + *rva;
    if (build_40.family() && wuwa_lgui_40::listed(reference))
        throw std::runtime_error(fmt::format("game build {:x} (4.0) has no match for reviewed site {:x}", live.timestamp, reference));
    const auto& build = wuwa_self_port::build38();
    if (const auto rva = wuwa_lgui_38::address(build, reference)) return live.base + *rva;
    if (build.family() && wuwa_lgui_38::listed(reference))
        throw std::runtime_error(fmt::format("game build {:x} (3.8) has no match for reviewed site {:x}", live.timestamp, reference));
    return wuwa_self_port::at(reference);
}
inline bool ui_range_matches(const compatibility::CodeRange& range) {
    const auto& live = wuwa_self_port::live();
    const auto read = [&](uint32_t rva, std::span<uint8_t> bytes) {
        return uint64_t(rva) + bytes.size() <= live.image_size &&
            checked::executable_site(live.base + rva, bytes.size(), GetModuleHandleW(nullptr)) &&
            checked::guarded_copy(bytes.data(), reinterpret_cast<const void*>(live.base + rva), bytes.size());
    };
    if (const auto reviewed = wuwa_lgui_40::check(wuwa_self_port::build40(), range.rva, range.size, range.fingerprint, read)) return *reviewed;
    const auto reviewed = wuwa_lgui_38::check(wuwa_self_port::build38(), range.rva, range.size, range.fingerprint, read);
    return reviewed ? *reviewed : wuwa_self_port::range_matches({range.rva, range.size, range.fingerprint});
}

// Each range at its place in the running build: raw hash on the reference build, unchanged
// apart from moved call/jump targets and RIP displacements on a self-ported one.
template<size_t N> inline bool verify_code(const std::array<compatibility::CodeRange, N>& ranges, const char* route) {
    size_t matched{}, total_bytes{};
    for (const auto& range : ranges) {
        if (ui_range_matches(range)) {
            ++matched;
        } else {
            // The pre-self-port wording (qa/matrix.json known_off matches it), plus the live place when moved.
            const auto& live = wuwa_self_port::live();
            const auto reviewed = ui_reviewed_40() ? wuwa_lgui_40::address(wuwa_self_port::build40(), range.rva) :
                wuwa_lgui_38::address(wuwa_self_port::build38(), range.rva);
            const auto found = reviewed ? reviewed : wuwa_self_port::find_rva(uint32_t(range.rva));
            std::vector<uint8_t> bytes(range.size);
            const bool readable = found && range.size && uint64_t(*found) + range.size <= live.image_size &&
                checked::executable_site(live.base + *found, range.size, GetModuleHandleW(nullptr)) &&
                checked::guarded_copy(bytes.data(), reinterpret_cast<const void*>(live.base + *found), range.size);
            const auto actual = readable ? wuwa_self_port::fnv(bytes) : 0xcbf29ce484222325ULL;
            spdlog::error("[WuWaLguiRedirect] code mismatch rva={:x} size={} readable={} expected={:x} actual={:x}{}",
                range.rva, range.size, readable, range.fingerprint, actual,
                live.state == wuwa_self_port::State::moved ? fmt::format(" live={}", found ? fmt::format("{:x}", *found) : "none") : "");
        }
        total_bytes += range.size;
    }
    spdlog::info("[WuWaLguiRedirect] code compatibility route={} matched={}/{} bytes={} build={}",
        route, matched, ranges.size(), total_bytes, wuwa_self_port::build_name());
    return matched == ranges.size();
}

struct CallbackGuard {
    State& s;
    DWORD error{GetLastError()};
    explicit CallbackGuard(State& value) : s{value} { AcquireSRWLockShared(&s.callbacks); }
    ~CallbackGuard() { ReleaseSRWLockShared(&s.callbacks); SetLastError(error); }
};

inline bool extent(uintptr_t texture, std::array<int32_t, 2>& size) noexcept {
    return checked::read_field(texture, 0x54, size) && size[0] >= 64 && size[0] <= 16384 &&
        size[1] >= 64 && size[1] <= 16384;
}

inline bool graph_resource(uintptr_t graph, uintptr_t& rhi,
        GraphStatus* diagnostic = nullptr, uintptr_t* observed_vtable = nullptr) noexcept {
    uintptr_t vtable{};
    GraphStatus status{GraphStatus::valid};
    if (!checked::read(graph, vtable)) status = GraphStatus::unreadable_object;
    else if (vtable != state().live.graph_vtable) status = GraphStatus::other_vtable;
    else if (!checked::read_field(graph, 0x10, rhi)) status = GraphStatus::unreadable_rhi;
    else if (rhi == 0) status = GraphStatus::null_rhi;
    if (diagnostic != nullptr) *diagnostic = status;
    if (observed_vtable != nullptr) *observed_vtable = vtable;
    return status == GraphStatus::valid;
}

// Describe a rejected colour without trusting it: guarded reads only, nothing is
// written or called. Offsets are verified in the Sep 8 capture: the RDG
// resource base constructor 0x4810e70 stores the debug name at +0x8, type at
// +0x18 and flag bits at +0x19; texture constructor 0xf09af0 copies the
// descriptor extent to +0x54/+0x58 and the pixel format to +0x68. Do not follow
// these offsets on another class. Repeated rejects need no string allocation.
inline RejectedDescription read_rejected(uintptr_t color, uintptr_t vtable, GraphStatus status) noexcept {
    const auto& s = state();
    RejectedDescription result{};
    result.status = status;
    // The graph vtable by its reference RVA, which WuWaLguiTargetPolicy compares; others by live RVA.
    if (vtable != 0 && vtable == s.live.graph_vtable) result.vtable_rva = graph_vtable_rva;
    else if (vtable >= s.base && vtable - s.base < checked::image_size) result.vtable_rva = vtable - s.base;
    if (status == GraphStatus::unreadable_object || vtable != s.live.graph_vtable) return result;
    uintptr_t name_pointer{};
    std::array<wchar_t, 48> text{};
    if (checked::read_field(color, 0x8, name_pointer) && name_pointer != 0 && checked::read(name_pointer, text)) {
        std::array<char, 48> narrow{};
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] == L'\0') { result.name = narrow; break; }
            if (text[i] < 0x20 || text[i] > 0x7e) break;
            narrow[i] = static_cast<char>(text[i]);
        }
    }
    result.metadata_valid = checked::read_field(color, 0x54, result.size)
        && checked::read_field(color, 0x68, result.format)
        && checked::read_field(color, 0x18, result.type)
        && checked::read_field(color, 0x19, result.flags);
    return result;
}

inline std::string describe_rejected(const RejectedDescription& value) {
    return fmt::format("reason={} name={} metadata_valid={} extent={}x{} format={} type={} flags={:02x} vtable_rva={:x}",
        static_cast<size_t>(value.status), value.name.data(), value.metadata_valid,
        value.size[0], value.size[1], value.format, value.type, value.flags, value.vtable_rva);
}

inline nlohmann::json sample_view_gate(uintptr_t view) {
    if (ui_reviewed_40() || wuwa_self_port::build38().family())
        return {{"unavailable", "3.8 and 4.0 world-label predicates have not been ported"}};
    // Raw inputs to the shipped 0x3825870 eligibility helper, inspected in
    // _docs/lgui-menu-stage0-contract-2026-09-24.md. No predicate is bypassed
    // and no helper is called. Unknown reads stay unknown, never "false".
    // These observations distinguish the main view from the native capture;
    // neither a count nor these flags alone prove an NPC label was rendered.
    uint32_t flags{}, stereo_pass{};
    uint8_t byte_ffe{}, byte_1000{};
    nlohmann::json result;
    result["flags_d964"] = checked::read_field(view, 0xd9d4, flags) ? nlohmann::json(flags) : nlohmann::json(nullptr);
    result["byte_ffe"] = checked::read_field(view, 0xffe, byte_ffe) ? nlohmann::json(byte_ffe) : nlohmann::json(nullptr);
    result["byte_1000"] = checked::read_field(view, 0x1000, byte_1000) ? nlohmann::json(byte_1000) : nlohmann::json(nullptr);
    result["stereo_pass_c90"] = checked::read_field(view, 0xc90, stereo_pass) ? nlohmann::json(stereo_pass) : nlohmann::json(nullptr);
    return result;
}

inline void sample_menu_stages(State& s, uintptr_t renderer, uintptr_t view, ViewContext view_context,
        const wuwa_lgui_route::Target& target) noexcept {
    // The setup's early gate walks the build's renderer view array;
    // it does not inspect only the view argument. Both count arrays are
    // required. See _docs/lgui-cvar-render-route-2026-09-08.md. These are
    // read-only observations, not claims that visibility predicates passed.
    const size_t context = size_t(view_context);
    if (context >= size_t(ViewContext::count)) return;
    constexpr std::array<const char*, 3> names{"hud", "tonemap", "capture"};
    const auto now = GetTickCount64();
    auto next = s.next_stage_sample[context].load(std::memory_order_relaxed);
    if (now < next || !s.next_stage_sample[context].compare_exchange_strong(next, now + 500)) return;
    try {
        uintptr_t list{};
        int32_t count{};
        if (!checked::read_field(renderer, ui_layout().renderer_views, list) || !checked::read_field(renderer, ui_layout().renderer_count, count) ||
            !list || count < 1 || count > 8 || list > UINTPTR_MAX - size_t(count) * ui_layout().view_stride) {
            SPDLOG_INFO_EVERY_N_SEC(5, "[WuWaLguiRedirect] menu_stages unavailable context={} renderer={:x} list={:x} count={}",
                names[context], renderer, list, count);
            return;
        }
        struct Sample {
            uintptr_t address{};
            std::array<int32_t, 6> early{}, dispatch{};
            uint32_t valid_mask{}, populated_mask{};
        };
        std::array<Sample, 8> samples{};
        size_t mask{};
        bool view_in_array{};
        for (int32_t j = 0; j < count; ++j) {
            auto& sample = samples[j];
            sample.address = list + size_t(j) * ui_layout().view_stride;
            view_in_array |= sample.address == view;
            for (size_t i = 0; i < 6; ++i) {
                const bool a = checked::read_field(sample.address, ui_layout().early_counts + i * 4, sample.early[i]);
                const bool b = checked::read_field(sample.address, ui_layout().dispatch_counts + i * 0x320, sample.dispatch[i]);
                if (!a || sample.early[i] < 0 || sample.early[i] > 100000) sample.early[i] = -1;
                if (!b || sample.dispatch[i] < 0 || sample.dispatch[i] > 100000) sample.dispatch[i] = -1;
                if (sample.early[i] >= 0 && sample.dispatch[i] >= 0) sample.valid_mask |= 1U << i;
                if (sample.early[i] > 0 && sample.dispatch[i] > 0) sample.populated_mask |= 1U << i;
            }
            mask |= sample.populated_mask;
        }
        // A mode change can reduce a two-view family to one. Give that path
        // its own initial samples, then retain a sparse continuing record.
        // The previous lifetime quota missed later NPC/menu states with the
        // same populated mask. The 500ms outer throttle still bounds work.
        const auto bucket = (context * 8 + size_t(count - 1)) * 64 + mask;
        const auto occurrence = s.menu_stage_samples[bucket].fetch_add(1, std::memory_order_relaxed) + 1;
        if (occurrence > 2 && occurrence % 20 != 0) return;
        auto details = nlohmann::json::array();
        for (int32_t j = 0; j < count; ++j) {
            const auto& sample = samples[j];
            details.push_back({{"index", j}, {"address", sample.address}, {"early_counts", sample.early},
                {"dispatch_counts", sample.dispatch}, {"valid_mask", sample.valid_mask}, {"populated_mask", sample.populated_mask},
                {"raw_view_gate", sample_view_gate(sample.address)}});
        }
        const nlohmann::json render_context{{"independent_eyes", target.independent_eyes},
            {"native_stereo_fix", target.native_stereo_fix}};
        spdlog::info("[WuWaLguiRedirect] menu_stages context={} mask={:02x} sample={} renderer={:x} view={:x} view_in_array={} stages={} argument_gate={} render_context={}",
            names[context], mask, occurrence, renderer, view, view_in_array, details.dump(),
            sample_view_gate(view).dump(), render_context.dump());
    } catch (...) { ++s.callback_errors; }
}

inline void note_rejected(State& s, const RejectedDescription& description) noexcept {
    try {
        // Best-effort per-target counts; the reason counters remain exact.
        // A periodic log writer must not stall a render callback.
        std::unique_lock lock{s.rejected_mutex, std::try_to_lock};
        if (!lock.owns_lock()) return;
        for (size_t i = 0; i < s.rejected_target_count; ++i) {
            if (s.rejected_targets[i].description == description) { ++s.rejected_targets[i].count; return; }
        }
        if (s.rejected_target_count == s.rejected_targets.size()) return;
        auto formatted = describe_rejected(description);
        s.rejected_targets[s.rejected_target_count++] = {description, 1, 0, formatted};
        lock.unlock();
        spdlog::info("[WuWaLguiRedirect] graph_reject_new {}", formatted);
    } catch (...) {}
}

inline bool writable(uintptr_t address, size_t size) noexcept {
    if (!address || !size || address > UINTPTR_MAX - size) return false;
    const auto end = address + size;
    while (address < end) {
        MEMORY_BASIC_INFORMATION info{};
        if (VirtualQuery(reinterpret_cast<void*>(address), &info, sizeof(info)) != sizeof(info) ||
            !checked::readable(info)) return false;
        const auto protection = info.Protect & 0xff;
        if (protection != PAGE_READWRITE && protection != PAGE_WRITECOPY &&
            protection != PAGE_EXECUTE_READWRITE && protection != PAGE_EXECUTE_WRITECOPY) return false;
        const auto begin = reinterpret_cast<uintptr_t>(info.BaseAddress);
        if (begin > address || info.RegionSize > UINTPTR_MAX - begin || begin + info.RegionSize <= address) return false;
        address = (std::min)(end, begin + info.RegionSize);
    }
    return true;
}

struct SetupRoute { uintptr_t color{}; bool suppress{}; bool menu{}; MenuTargets targets{}; };
struct SetupContext { uintptr_t graph{}; bool menu{}, stage3{}; MenuTargets targets{}; };
inline thread_local SetupContext active_setup{};
inline thread_local MenuFitReceipt menu_fit_receipt{};
inline thread_local MenuFitReceipt transient_fit_receipt{}; // stage-2 Tonemap copy, NSF
// FSceneView +0 is its family; the family's FRenderTarget is at +0x18 (as read by
// WuWaLguiProbe), then the scene at +0x20.
inline uintptr_t family_render_target(uintptr_t view) noexcept {
    uintptr_t family{}, render_target{};
    if (!checked::read_field(view, 0, family) || !family || !checked::read_field(family, 0x18, render_target)) return 0;
    return render_target;
}

// Native stereo fix: remember which family render target draws into the main
// target and which into the second eye's capture, from setups whose target is known.
inline void learn_eye(State& s, uintptr_t view, uintptr_t source, const wuwa_lgui_route::Target& target) noexcept {
    if (!target.native_stereo_fix || !source || !target.game) return;
    const bool main = source == target.game;
    const bool capture = target.capture && target.capture != target.game && source == target.capture;
    if (!main && !capture) return;
    const auto render_target = family_render_target(view);
    if (!render_target) return;
    (main ? s.main_family_target : s.capture_family_target).store(render_target, std::memory_order_relaxed);
}
struct ScopedSetupContext {
    SetupContext previous{active_setup};
    explicit ScopedSetupContext(SetupContext value) { active_setup = value; }
    ~ScopedSetupContext() { active_setup = previous; }
};

inline uintptr_t register_ui_target(State& s, const wuwa_lgui_route::Target& target,
        uintptr_t builder, const std::array<int32_t, 2>& ui_size) {
        uintptr_t pooled{};
        reinterpret_cast<Wrap>(s.live.wrap)(&pooled, target.ui, target_name);
        if (!pooled) { record_invalid(s, s.invalid_wrap); return 0; }
        uintptr_t vtable{}, release{};
        if (!checked::read(pooled, vtable) || vtable != s.live.pooled_vtable ||
            !checked::read_field(vtable, 0x40, release) || release != s.live.release) {
            // A layout mismatch is exceptional: do not invoke an unknown virtual.
            // Stop further engine calls. Retain this one wrapper until exit.
            s.active.store(false, std::memory_order_release);
            record_invalid(s, s.invalid_release);
            return 0;
        }
        struct OwnedTarget {
            uintptr_t value, release;
            ~OwnedTarget() { reinterpret_cast<Release>(release)(value); }
        } owned{pooled, release};
        // Selector 0 uses the targetable RHI at pooled+8. Flags 0 are the
        // ordinary registration mode. Both are traced in the shipped function.
        const auto graph = reinterpret_cast<Register>(s.live.registration)(
            builder, &pooled, target_name, 0, 0);
        uintptr_t result_rhi{};
        std::array<int32_t, 2> result_size{};
        if (!graph_resource(graph, result_rhi) || result_rhi != target.ui ||
            !extent(graph, result_size) || result_size != ui_size) { record_invalid(s, s.invalid_registration); return 0; }
        ++s.registered;
        s.last_graph.store(graph, std::memory_order_relaxed);
    return graph;
}

inline SetupRoute route_setup(uintptr_t renderer, uintptr_t builder, uintptr_t color, uintptr_t view) noexcept {
    auto& s = state();
    CallbackGuard guard{s};
    const SetupRoute unchanged{color, false};
    if (!s.active.load(std::memory_order_acquire)) return unchanged;
    s.calls.fetch_add(1, std::memory_order_relaxed);
    try {
        const auto target = s.provider ? s.provider() : wuwa_lgui_route::Target{};
        if (!target.redirect_enabled) return unchanged;
        std::array<int32_t, 2> ui_size{};
        if (!target.ui || !target.game || !extent(target.ui, ui_size)) { ++s.no_target; return unchanged; }
        uintptr_t source{};
        uint8_t depth_flag{};
        GraphStatus graph_status{};
        uintptr_t graph_vtable{};
        bool transient_menu{};
        if (!graph_resource(color, source, &graph_status, &graph_vtable)) {
            const auto description = read_rejected(color, graph_vtable, graph_status);
            std::array<int32_t, 2> game_size{};
            const bool known_menu_target = extent(target.game, game_size) &&
                is_transient_menu_candidate(description, game_size);
            if (known_menu_target) sample_menu_stages(s, renderer, view, ViewContext::tonemap, target);
            auto eye = TransientEye::main;
            if (known_menu_target && target.native_stereo_fix) {
                eye = transient_eye(family_render_target(view), s.main_family_target.load(std::memory_order_relaxed),
                    s.capture_family_target.load(std::memory_order_relaxed));
                if (eye == TransientEye::unknown) ++s.menu_eye_unknown;
            }
            if (target.menu_redirect_enabled && known_menu_target && eye == TransientEye::capture) {
                // The main eye's copy went to the UI panel; omit this one only after
                // that copy was fitted, never on a registration alone.
                if (s.mode == Mode::redirect &&
                    transient_fit_receipt.consume(MenuTargets{target.ui, target.game, target.capture}, GetTickCount64())) {
                    ++s.menu_capture_suppressed;
                    return {color, true};
                }
                ++s.menu_capture_pending;
                return unchanged;
            }
            if (target.menu_redirect_enabled && known_menu_target && eye == TransientEye::main) {
                transient_menu = true;
                if (++s.menu_candidates <= 3) {
                    spdlog::info("[WuWaLguiRedirect] menu_candidate color={:x} game_size={}x{} {}",
                        color, game_size[0], game_size[1], describe_rejected(description));
                }
            } else {
                record_invalid(s, s.invalid_graph);
                const auto category = static_cast<size_t>(graph_status);
                const auto count = s.graph_rejections[category].fetch_add(1, std::memory_order_relaxed) + 1;
                note_rejected(s, description);
                // Three examples per reason, not per-frame logging. Never inspect
                // the RHI field of an object whose class guard did not match.
                if (count <= 3) {
                    spdlog::info("[WuWaLguiRedirect] graph_sample reason={} color={:x} vtable={:x} expected_vtable={:x} rhi={:x} game={:x} ui={:x} capture={:x} {}",
                        category, color, graph_vtable, s.live.graph_vtable, source,
                        target.game, target.ui, target.capture, describe_rejected(description));
                }
                return unchanged;
            }
        }
        if (!transient_menu && source == target.game) sample_menu_stages(s, renderer, view, ViewContext::hud, target);
        else if (!transient_menu && target.capture && source == target.capture)
            sample_menu_stages(s, renderer, view, ViewContext::capture, target);
        if (!checked::read_field(view, ui_layout().depth_flag, depth_flag)) { record_invalid(s, s.invalid_view); return unchanged; }
        if (!transient_menu) learn_eye(s, view, source, target);
        s.last_source.store(source, std::memory_order_relaxed);
        s.last_ui.store(target.ui, std::memory_order_relaxed);
        s.last_capture.store(target.capture, std::memory_order_relaxed);
        if (source == target.ui) { ++s.foreign_color; return unchanged; }
        // September 20 gameplay matched the remaining HUD color RHI exactly
        // to the native-stereo scene capture (displayed left with swap-eyes).
        // Suppress only its screen-HUD setup, after a main-target UI pass has
        // been fitted to this UI texture. Preserve unknown/depth-bound draws
        // and the entire scene capture that supplies the other eye's scene.
        if (s.mode == Mode::redirect && target.capture && target.capture != target.game && source == target.capture) {
            if (depth_flag) { ++s.depth_bound; return unchanged; }
            const auto fitted_ui = s.last_fitted_ui.load(std::memory_order_acquire);
            if (fitted_ui != target.ui) {
                ++s.capture_pending;
                return unchanged;
            }
            ++s.capture_suppressed;
            return {color, true};
        }
        if (!transient_menu && source != target.game) { ++s.foreign_color; return unchanged; }
        if (depth_flag) { ++s.depth_bound; return unchanged; }

        const auto graph = register_ui_target(s, target, builder, ui_size);
        if (!graph) return unchanged;
        if (s.mode == Mode::redirect) {
            ++s.redirected;
            if (transient_menu) {
                ++s.menu_redirected;
                wuwa_menu::transient_menu_at.store(GetTickCount64(),std::memory_order_relaxed);
            }
            return {graph, false, transient_menu};
        }
    } catch (...) { ++s.callback_errors; }
    return unchanged;
}

// Verified setup ABI: four pointer registers, view at entry RSP+0x28, one
// 32-bit stack argument at +0x30, and void return (including no-mesh exits).
// Use a normal return for a duplicate; do not edit the game's return stack.
inline void setup_callback(uintptr_t renderer, uintptr_t builder, uintptr_t color,
        uintptr_t depth, uintptr_t view, uint32_t arg6) {
    const auto route = route_setup(renderer, builder, color, view);
    // The pass constructor runs synchronously inside this setup. Correlate
    // it with this exact invocation, not a cached graph shared by HUD calls.
    ScopedSetupContext scope{{route.color != color ? route.color : 0, route.menu, false}};
    // route_setup releases our callback lock before the original can enter
    // pass_callback. Keep game exceptions outside the instrumentation catch.
    if (!route.suppress) state().setup.call<void>(renderer, builder, route.color, depth, view, arg6);
}

// Stage 3 is a separate screen-canvas route. Its NSF main/capture identities
// were observed on September 27. It has its own successful-draw receipt;
// stage 2's last_fitted_ui is not sufficient to suppress a menu copy.
inline SetupRoute route_menu_setup(uintptr_t builder, uintptr_t color, uintptr_t depth, uintptr_t view) noexcept {
    auto& s = state();
    CallbackGuard guard{s};
    const SetupRoute unchanged{color, false};
    if (!s.active.load(std::memory_order_acquire) || !s.menu_ready.load(std::memory_order_acquire)) return unchanged;
    ++s.stage3_calls;
    try {
        const auto target = s.provider ? s.provider() : wuwa_lgui_route::Target{};
        uintptr_t source{}, vtable{};
        GraphStatus status{};
        graph_resource(color, source, &status, &vtable);
        const auto description = read_rejected(color, vtable, status);
        if (source == target.game || !target.redirect_enabled || !target.menu_redirect_enabled)
            menu_fit_receipt.reset();
        learn_eye(s, view, source, target);
        int32_t early{}, dispatch{};
        uint8_t depth_flag{}, constrain_flag{};
        float aspect{};
        const bool view_ok = checked::read_field(view, ui_layout().early_counts + 3 * 4, early) && checked::read_field(view, ui_layout().dispatch_counts + 3 * 0x320, dispatch) &&
            checked::read_field(view, ui_layout().depth_flag, depth_flag) && checked::read_field(view, 0x2d9, constrain_flag) &&
            checked::read_field(view, 0x2dc, aspect);
        const bool populated = view_ok && early > 0 && early <= 100000 && dispatch > 0 && dispatch <= 100000;
        {
            std::unique_lock lock{s.menu_observations_mutex, std::try_to_lock};
            if (lock.owns_lock() && s.menu_observation_count < s.menu_observations.size()) {
                bool seen{};
                for (size_t i = 0; i < s.menu_observation_count; ++i) {
                    const auto& sample = s.menu_observations[i];
                    if (sample.target == description && sample.depth == depth_flag &&
                        sample.constrained == constrain_flag && sample.populated == populated) { seen = true; break; }
                }
                if (!seen) {
                    s.menu_observations[s.menu_observation_count++] = {description, depth_flag, constrain_flag, populated};
                    ++s.stage3_samples;
                    lock.unlock();
                    spdlog::info("[WuWaLguiRedirect] stage3_target color={:x} rhi={:x} game_match={} ui_match={} capture_match={} depth={:x} depth_flag={} view_ok={} constrained={} aspect={} counts={}/{} menu_enabled={} {}",
                        color, source, source != 0 && source == target.game, source != 0 && source == target.ui,
                        source != 0 && source == target.capture, depth, depth_flag, view_ok, constrain_flag,
                        aspect, early, dispatch, target.menu_redirect_enabled, describe_rejected(description));
                }
            }
        }
        if (!populated) { ++s.stage3_empty; return unchanged; }
        if (depth_flag || !std::isfinite(aspect) || (constrain_flag && aspect > 0.0f)) return unchanged;
        std::array<int32_t, 2> ui_size{}, game_size{}, capture_size{};
        if (!target.ui || !target.game || !extent(target.ui, ui_size) || !extent(target.game, game_size) ||
            !source) return unchanged;
        if (target.capture && source == target.capture) extent(target.capture, capture_size);
        const MenuTargets targets{target.ui, target.game, target.capture};
        const auto route = stage3_route(description, targets, source, game_size, capture_size, target.native_stereo_fix);
        // Menu detection is also used by camera suspension and hidden-UI hints.
        // It must not disappear merely because extraction is switched off.
        if (route != MenuRoute::unchanged)
            wuwa_menu::screen_overlay_at.store(GetTickCount64(),std::memory_order_relaxed);
        if (!target.redirect_enabled || !target.menu_redirect_enabled) return unchanged;
        if (route == MenuRoute::capture && s.mode == Mode::redirect) {
            if (!menu_fit_receipt.consume(targets, GetTickCount64())) {
                ++s.stage3_capture_pending;
                return unchanged;
            }
            ++s.stage3_capture_suppressed;
            return {color, true, true};
        }
        if (route != MenuRoute::main) return unchanged;
        const auto graph = register_ui_target(s, target, builder, ui_size);
        if (graph && s.mode == Mode::redirect) {
            ++s.stage3_redirected;
            wuwa_menu::screen_overlay_at.store(GetTickCount64(),std::memory_order_relaxed);
            return {graph, false, true, targets};
        }
    } catch (...) { ++s.callback_errors; }
    return unchanged;
}

// The stage 3 setup has the same six-argument ABI, but its separate pass
// constructor and dispatcher must not be confused with the HUD stage.
inline void menu_setup_callback(uintptr_t renderer, uintptr_t builder, uintptr_t color,
        uintptr_t depth, uintptr_t view, uint32_t arg6) {
    const auto route = route_menu_setup(builder, color, depth, view);
    ScopedSetupContext scope{{route.color != color ? route.color : 0, route.menu, true,
        route.targets}};
    if (!route.suppress) state().menu_setup.call<void>(renderer, builder, route.color, depth, view, arg6);
}

inline void fit_pass(safetyhook::Context& context, bool stage3) noexcept {
    auto& s = state();
    CallbackGuard guard{s};
    if (!s.active.load(std::memory_order_acquire) || s.mode != Mode::redirect ||
        !active_setup.graph || active_setup.stage3 != stage3) return;
    try {
        uintptr_t color{}, rhi{}, capture{};
        std::array<int32_t, 2> ui_size{};
        const auto target = s.provider ? s.provider() : wuwa_lgui_route::Target{};
        // R8 is the real pass parameter-data argument. Its +0x10 binding is
        // proven by the metadata and converter, not a scan for equal pointers.
        if (!checked::read_field(context.r8, 0x10, color) || !graph_resource(color, rhi) ||
            color != active_setup.graph || !target.ui || rhi != target.ui || !extent(color, ui_size)) return;
        // This constructor copies exactly 0x100 bytes of its fifth argument.
        // Change only its declared rectangle before that copy; no view or
        // projection object is changed. The engine owns the deferred payload.
        if (!checked::read_field(context.rsp, 0x28, capture) || capture > UINTPTR_MAX - 0x100 ||
            !writable(capture + 0x14, 16)) { record_invalid(s, s.invalid_pass_storage); return; }
        std::array<int32_t, 4> original{};
        if (!checked::read_field(capture, 0x14, original) || original[0] < 0 || original[1] < 0 ||
            original[2] <= original[0] || original[3] <= original[1] ||
            original[2] > 32768 || original[3] > 32768) { record_invalid(s, s.invalid_pass_rect); return; }
        const std::array<int32_t, 4> fitted{0, 0, ui_size[0], ui_size[1]};
        if (checked::guarded_copy(reinterpret_cast<void*>(capture + 0x14), fitted.data(), sizeof(fitted))) {
            if (stage3) {
                if (active_setup.targets == MenuTargets{target.ui, target.game, target.capture})
                    menu_fit_receipt.fitted(active_setup.targets, GetTickCount64());
                if (s.stage3_fitted.fetch_add(1) == 0) {
                    spdlog::info("[WuWaLguiRedirect] stage3_fit original={},{},{},{} ui={}x{}",
                        original[0], original[1], original[2], original[3], ui_size[0], ui_size[1]);
                }
            } else {
                ++s.fitted;
                if (active_setup.menu) {
                    ++s.menu_fitted;
                    transient_fit_receipt.fitted(MenuTargets{target.ui, target.game, target.capture}, GetTickCount64());
                }
                s.last_fitted_ui.store(target.ui, std::memory_order_release);
            }
        }
        else record_invalid(s, s.invalid_pass_write);
    } catch (...) { ++s.callback_errors; }
}

inline void pass_callback(safetyhook::Context& context) noexcept { fit_pass(context, false); }
inline void menu_pass_callback(safetyhook::Context& context) noexcept { fit_pass(context, true); }

struct WorldRoute {
    uintptr_t views{};
    wuwa_world_labels::TextureRect color{}, depth{};
    std::optional<wuwa_world_labels::Plan> plan;
};

inline WorldRoute world_route(uintptr_t renderer, uintptr_t color, uintptr_t depth,
        uintptr_t view, uint32_t view_index, uintptr_t caller) noexcept {
    auto& s = state();
    CallbackGuard guard{s};
    WorldRoute result{};
    if (!s.active.load(std::memory_order_acquire)) return result;
    ++s.world_calls;
    try {
        const auto target = s.provider ? s.provider() : wuwa_lgui_route::Target{};
        if (caller != s.live.world_caller) { ++s.world_caller_skips; return result; }
        if (!target.world_labels_enabled) { ++s.world_disabled_skips; return result; }
        if (target.native_stereo_fix || target.independent_eyes) { ++s.world_mode_skips; return result; }
        // Only the verified last-view caller is expanded. Do not replay a pass
        // from another caller, monoscopic capture, Native Fix or AFR family.
        wuwa_world_labels::Layout layout{};
        uintptr_t views{}, cv{}, dv{}, color_rhi{};
        if (!checked::read_field(renderer, ui_layout().renderer_views, views) || !views ||
            !checked::read_field(renderer, ui_layout().renderer_count, layout.views) || layout.views != 2 ||
            views > UINTPTR_MAX - ui_layout().view_stride || view != views + ui_layout().view_stride ||
            !checked::read(color, result.color) || !checked::read(depth, result.depth) ||
            !checked::read(result.color.graph, cv) || !checked::read(result.depth.graph, dv) ||
            cv != s.live.graph_vtable || dv != cv ||
            !graph_resource(result.color.graph, color_rhi) || color_rhi != target.game ||
            !extent(target.game, layout.game_extent) ||
            !extent(result.color.graph, layout.color_extent) || !extent(result.depth.graph, layout.depth_extent) ||
            !checked::read_field(views, 0xc90, layout.first_pass) ||
            !checked::read_field(view, 0xc90, layout.second_pass) ||
            !checked::read_field(views, ui_layout().early_counts, layout.first_early_count) ||
            !checked::read_field(views, ui_layout().dispatch_counts, layout.first_dispatch_count)) {
            ++s.world_guard_skips;
            return result;
        }
        layout.argument_index = 1;
        layout.argument_view_index = view_index;
        layout.color_input = result.color.rect;
        layout.depth_input = result.depth.rect;
        for (size_t i = 0; i < 2; ++i) {
            const auto eye = views + i * ui_layout().view_stride;
            if (!checked::read_field(eye, 0x2f8, layout.rects_2f8[i]) ||
                !checked::read_field(eye, ui_layout().render_rect, layout.rects_1e30[i])) {
                ++s.world_guard_skips;
                return result;
            }
        }
        if (layout.first_early_count > 0 && layout.first_dispatch_count > 0 && ++s.world_samples <= 3) {
            uintptr_t rhi{};
            GraphStatus status{};
            graph_resource(result.color.graph, rhi, &status);
            spdlog::info("[WuWaWorldLabels] input {}", nlohmann::json{
                {"argument_view_index", view_index}, {"color_graph", result.color.graph},
                {"color_rhi", rhi}, {"game_rhi", target.game}, {"matches_game", rhi == target.game},
                {"color_description", describe_rejected(read_rejected(result.color.graph, cv, status))},
                {"color_input", layout.color_input}, {"depth_input", layout.depth_input}}.dump());
        }
        result.plan = wuwa_world_labels::plan(layout);
        if (result.plan) {
            result.views = views;
            if (++s.world_prepared <= 2) {
                spdlog::info("[WuWaWorldLabels] prepared {}", nlohmann::json{
                    {"color", result.plan->color}, {"depth", result.plan->depth},
                    {"color_extent", layout.color_extent}, {"depth_extent", layout.depth_extent},
                    {"argument_view_index", view_index}}.dump());
            }
        } else if (layout.first_early_count > 0 && layout.first_dispatch_count > 0 && ++s.world_layout_skips <= 3) {
            spdlog::info("[WuWaWorldLabels] unsupported layout; original retained {}", nlohmann::json{
                {"game_extent", layout.game_extent}, {"color_extent", layout.color_extent},
                {"depth_extent", layout.depth_extent}, {"color_input", layout.color_input},
                {"depth_input", layout.depth_input}, {"rects_2f8", layout.rects_2f8},
                {"rects_1e30", layout.rects_1e30}, {"passes", {layout.first_pass, layout.second_pass}},
                {"argument_view_index", view_index}}.dump());
        }
    } catch (...) { result.plan.reset(); ++s.callback_errors; }
    return result;
}

inline void world_setup_callback(uintptr_t renderer, uintptr_t builder, uintptr_t color,
        uintptr_t depth, uintptr_t view, uint32_t view_index) {
    const auto route = world_route(renderer, color, depth, view, view_index, reinterpret_cast<uintptr_t>(_ReturnAddress()));
    // All original engine calls remain outside the instrumentation catch. The
    // verified setup copies these local records into graph-owned pass storage.
    // Add the missing view, then retain the original call and pointers exactly.
    // The sixth argument is the renderer's view index: traced through the
    // post-process delegate and used by the per-view uniform builder. View 0
    // must get index 0, not the index from the last-view call we intercepted.
    if (route.plan) {
        const wuwa_world_labels::TextureRect c{route.color.graph, route.plan->color[0]};
        const wuwa_world_labels::TextureRect d{route.depth.graph, route.plan->depth[0]};
        state().world_setup.call<void>(renderer, builder, reinterpret_cast<uintptr_t>(&c),
            reinterpret_cast<uintptr_t>(&d), route.views, uint32_t{0});
    }
    state().world_setup.call<void>(renderer, builder, color, depth, view, view_index);
}

inline void install_world_labels(State& s) noexcept {
    try {
        checked::require(verify_code(compatibility::world_label_code_ranges, "world-labels"), "World-label route code mismatch");
        s.live.world_caller = ui_address(0x4116523);
        auto hook = safetyhook::InlineHook::create(reinterpret_cast<void*>(ui_address(0x4116a70)),
            &world_setup_callback, safetyhook::InlineHook::StartDisabled);
        checked::require(hook.has_value(), "Cannot create world-label setup hook");
        s.world_setup = std::move(*hook);
        checked::require(s.world_setup.enable().has_value(), "Cannot enable world-label setup hook");
        spdlog::info("[WuWaWorldLabels] candidate installed; per-eye rectangles required; controlled by VR_WuWaWorldLabelsStereo");
    } catch (const std::exception& e) {
        try { if (s.world_setup && !s.world_setup.disable()) ++s.callback_errors; } catch (...) { ++s.callback_errors; }
        spdlog::warn("[WuWaWorldLabels] unavailable; existing HUD/menu route retained: {}", e.what());
    }
}

inline void observe_stage0(safetyhook::Context& context,bool dispatch) noexcept {
    if (!wuwa_motion::active()) return;
    auto& s=state();
    CallbackGuard guard{s};
    if (!s.active.load(std::memory_order_acquire)) return;
    try {
        std::string recording_id;
        {
            std::unique_lock recording_lock{wuwa_motion::mutex,std::try_to_lock};
            if (!recording_lock.owns_lock() || !wuwa_motion::active()) return;
            recording_id=wuwa_motion::id;
        }
        uintptr_t address{};
        if (dispatch) address=context.rsi;
        else if (!checked::read_field(context.rsp,0x28,address)) return;
        wuwa_lgui_stage0::Payload payload{};
        if (!checked::read(address,payload) || !payload.renderer || !payload.view) return;
        uintptr_t views{};int32_t count{};
        if (!checked::read_field(payload.renderer,ui_layout().renderer_views,views) || !checked::read_field(payload.renderer,ui_layout().renderer_count,count) ||
            !views || count<1 || count>8 || payload.view<views) return;
        const auto distance=payload.view-views;
        if (distance%ui_layout().view_stride || distance/ui_layout().view_stride>=static_cast<uint64_t>(count)) return;
        const auto index=static_cast<size_t>(distance/ui_layout().view_stride);
        const auto now=GetTickCount64();auto& next=s.next_stage0_sample[(dispatch ? 8 : 0)+index];
        auto prior=next.load(std::memory_order_relaxed);
        if (now<prior || !next.compare_exchange_strong(prior,now+1000)) return;
        nlohmann::json sample{{"clock_ms",now},{"unix_ms",wuwa_motion::unix_ms()},
            {"event",dispatch ? "before_draw_dispatch" : "pass_constructed"},{"view_index",index},
            {"renderer",payload.renderer},{"view",payload.view},{"view_count",count},
            {"viewport",payload.viewport},{"color_extent",payload.color_extent},{"color_rect",payload.color_rect},
            {"depth_extent",payload.depth_extent},{"depth_rect",payload.depth_rect},{"scale",payload.scale},
            {"viewport_valid",wuwa_lgui_stage0::rectangle_valid(payload.viewport,payload.color_extent)},
            {"color_rect_valid",wuwa_lgui_stage0::rectangle_valid(payload.color_rect,payload.color_extent)},
            {"depth_rect_valid",wuwa_lgui_stage0::rectangle_valid(payload.depth_rect,payload.depth_extent)},
            {"view_gate",sample_view_gate(payload.view)}};
        if (dispatch) {
            // Verified RBP-relative local uniform storage after both viewport
            // helpers, immediately before the existing draw dispatcher CALL.
            std::array<float,64> matrices{};std::array<float,4> depth_uv{};
            if (checked::read_field(context.rbp,0x410,matrices)) sample["uniform_prefix_64_floats"]=matrices;
            if (checked::read_field(context.rbp,0x830,depth_uv)) sample["depth_scale_bias"]=depth_uv;
        }
        wuwa_motion::append_render_stage0(std::move(sample),recording_id);
    } catch (...) { ++s.callback_errors; }
}
inline void stage0_construct_callback(safetyhook::Context& context) noexcept { observe_stage0(context,false); }
inline void stage0_dispatch_callback(safetyhook::Context& context) noexcept { observe_stage0(context,true); }
inline void disable_stage0_probe(State& s) noexcept {
    try { if(s.stage0_construct && !s.stage0_construct.disable()) ++s.callback_errors; } catch (...) { ++s.callback_errors; }
    try { if(s.stage0_dispatch && !s.stage0_dispatch.disable()) ++s.callback_errors; } catch (...) { ++s.callback_errors; }
}
inline void install_stage0_probe(State& s) noexcept {
    try {
        checked::require(verify_code(compatibility::stage0_probe_code_ranges,"stage0-recording"),"Stage-0 probe code mismatch");
        auto constructor=safetyhook::MidHook::create(reinterpret_cast<void*>(ui_address(0x40f7be0)),&stage0_construct_callback,safetyhook::MidHook::StartDisabled);
        auto dispatch=safetyhook::MidHook::create(reinterpret_cast<void*>(ui_address(0x40fb64c)),&stage0_dispatch_callback,safetyhook::MidHook::StartDisabled);
        checked::require(constructor.has_value() && dispatch.has_value(),"Cannot create stage-0 recording probe");
        s.stage0_construct=std::move(*constructor);s.stage0_dispatch=std::move(*dispatch);
        checked::require(s.stage0_construct.enable().has_value() && s.stage0_dispatch.enable().has_value(),"Cannot enable stage-0 recording probe");
        spdlog::info("[WuWaLguiStage0] Read-only probe installed; samples only during motion recording. No render parameters are changed.");
    } catch (const std::exception& e) {
        disable_stage0_probe(s);
        spdlog::warn("[WuWaLguiStage0] Probe unavailable; HUD/menu route retained: {}",e.what());
    }
}

inline void disable_menu(State& s) noexcept {
    s.menu_ready.store(false, std::memory_order_release);
    try { if (s.menu_setup) { const auto result = s.menu_setup.disable(); if (!result) ++s.callback_errors; } } catch (...) { ++s.callback_errors; }
    try { if (s.menu_pass) { const auto result = s.menu_pass.disable(); if (!result) ++s.callback_errors; } } catch (...) { ++s.callback_errors; }
}

inline void install_menu(State& s) noexcept {
    try {
        checked::require(verify_code(compatibility::menu_code_ranges, "menu-stage3"),
            "Menu stage code changed; preserving HUD-only hooks");
        uintptr_t thunk{};
        checked::require(checked::read(ui_address(0x7feada8) + sizeof(uintptr_t), thunk) &&
            thunk == ui_address(0x410bfc0), "Menu execute vtable changed; preserving HUD-only hooks");
        s.live.menu_setup = ui_address(menu_setup_rva);
        s.live.menu_pass = ui_address(menu_pass_rva);
        auto setup = safetyhook::InlineHook::create(reinterpret_cast<void*>(s.live.menu_setup),
            &menu_setup_callback, safetyhook::InlineHook::StartDisabled);
        checked::require(setup.has_value(), "Cannot create menu setup hook");
        s.menu_setup = std::move(*setup);
        auto pass = safetyhook::MidHook::create(reinterpret_cast<void*>(s.live.menu_pass),
            &menu_pass_callback, safetyhook::MidHook::StartDisabled);
        checked::require(pass.has_value(), "Cannot create menu pass hook");
        s.menu_pass = std::move(*pass);
        checked::require(s.menu_pass.enable().has_value(), "Cannot enable menu pass hook");
        checked::require(s.menu_setup.enable().has_value(), "Cannot enable menu setup hook");
        s.menu_ready.store(true, std::memory_order_release);
        spdlog::info("[WuWaLguiRedirect] stage3 installed setup={:x} pass={:x}; extraction follows menu toggle", menu_setup_rva, menu_pass_rva);
    } catch (const std::exception& error) {
        disable_menu(s);
        try { spdlog::error("[WuWaLguiRedirect] stage3 unavailable: {}", error.what()); } catch (...) {}
    } catch (...) { disable_menu(s); }
}

// Each site is the instruction after the left-eye GetProjectionData call,
// where the function starts reading the constrained view rect at rsp/rbp + offset.
struct ViewportSite { uintptr_t rva; uint32_t offset; bool rbp; };
inline constexpr std::array<ViewportSite, 5> viewport_sites{{
    {0xc63d49, 0xe0, false}, // GetProjectionMatrix: inlined canvas size
    {0xc66d81, 0xd0, false}, // view-rect getter: mouse ray, scaler
    {0xc66e86, 0xd0, false}, // GetViewportSize: scaler layout, Project3DToScreen
    {0xc94863, 0x40, true},  // UI point -> viewport pixels (controller button presses)
    {0xc94d2e, 0x30, true},  // UI point -> normalised viewport point
}};
template<size_t I> void viewport_callback(safetyhook::Context& c) noexcept {
    constexpr auto site = viewport_sites[I];
    wuwa_lgui_viewport::record(reinterpret_cast<const int32_t*>((site.rbp ? c.rbp : c.rsp) + site.offset));
    if constexpr (I == 1) {
        // The view-rect getter pushes rdi and reserves 0x130 (fingerprinted with the function), so
        // its return address is at rsp + 0x138 here too.
        const auto ret = *reinterpret_cast<const uintptr_t*>(c.rsp + 0x138);
        if (wuwa_lgui_viewport::pointer_ray_caller(ret - state().base)) {
            // The pointer ray (0xd58a50) keeps its event data in rbp across the call.
            wuwa_lgui_viewport::rewrite_pointer_ray(c.rsp, site.offset, reinterpret_cast<const uint8_t*>(c.rbp));
            return;
        }
    }
    if constexpr (I == 3 || I == 4) {
        wuwa_lgui_viewport::rewrite_input(c.rbp, site.offset, static_cast<uint32_t>(I));
        return;
    }
    if constexpr (I == 2) {
        // GetViewportSize pushes r14 and reserves 0x130 (fingerprinted with the function), so its
        // return address is at rsp + 0x138 here.
        const auto ret = *reinterpret_cast<const uintptr_t*>(c.rsp + 0x138);
        if (!wuwa_lgui_viewport::allow_caller(ret - state().base)) return;
    }
    wuwa_lgui_viewport::rewrite(site.rbp ? c.rbp : c.rsp, site.offset, static_cast<uint32_t>(I));
}

inline void disable_viewport(State& s) noexcept {
    wuwa_lgui_viewport::state().installed.store(false, std::memory_order_release);
    wuwa_lgui_viewport::update(false, false, 0, 0);
    for (auto& hook : s.viewport) {
        try { if (hook && !hook.disable()) ++s.callback_errors; } catch (...) { ++s.callback_errors; }
    }
}

inline void install_viewport(State& s) noexcept {
    try {
        checked::require(verify_code(compatibility::viewport_code_ranges, "lgui-viewport"),
            "LGUI canvas code changed; full VR keeps the eye-shaped UI");
        // Callers are matched by return address in the running build; one not found counts as "other".
        wuwa_lgui_viewport::set_live_returns([](uint32_t rva) {
            if (const auto live = wuwa_lgui_40::address(wuwa_self_port::build40(), rva)) return *live;
            return wuwa_self_port::find_rva(rva).value_or(0);
        });
        std::array<uintptr_t, viewport_sites.size()> sites{};
        for (size_t i = 0; i < viewport_sites.size(); ++i) sites[i] = ui_address(uint32_t(viewport_sites[i].rva));
        constexpr std::array<safetyhook::MidHookFn, 5> callbacks{viewport_callback<0>, viewport_callback<1>,
            viewport_callback<2>, viewport_callback<3>, viewport_callback<4>};
        static_assert(callbacks.size() == viewport_sites.size());
        for (size_t i = 0; i < viewport_sites.size(); ++i) {
            auto hook = safetyhook::MidHook::create(reinterpret_cast<void*>(sites[i]),
                callbacks[i], safetyhook::MidHook::StartDisabled);
            checked::require(hook.has_value(), "Cannot create LGUI viewport hook");
            s.viewport[i] = std::move(*hook);
        }
        for (auto& hook : s.viewport) checked::require(hook.enable().has_value(), "Cannot enable LGUI viewport hook");
        wuwa_lgui_viewport::state().installed.store(true, std::memory_order_release);
        spdlog::info("[WuWaLguiViewport] installed sites={:x},{:x},{:x},{:x},{:x}; full VR UI uses the window size",
            viewport_sites[0].rva, viewport_sites[1].rva, viewport_sites[2].rva, viewport_sites[3].rva, viewport_sites[4].rva);
    } catch (const std::exception& error) {
        disable_viewport(s);
        try { spdlog::error("[WuWaLguiViewport] unavailable: {}", error.what()); } catch (...) {}
    } catch (...) { disable_viewport(s); }
}

// Caller holds administration. Never hold callbacks exclusively while
// SafetyHook suspends/relocates threads during disable.
inline void disable(State& s) noexcept {
    s.active.store(false, std::memory_order_release);
    disable_viewport(s);
    disable_menu(s);
    disable_stage0_probe(s);
    try { if (s.world_setup && !s.world_setup.disable()) ++s.callback_errors; } catch (...) { ++s.callback_errors; }
    try { if (s.setup) { const auto result = s.setup.disable(); if (!result) ++s.callback_errors; } } catch (...) { ++s.callback_errors; }
    try { if (s.pass) { const auto result = s.pass.disable(); if (!result) ++s.callback_errors; } } catch (...) { ++s.callback_errors; }
    AcquireSRWLockExclusive(&s.callbacks);
    s.provider = nullptr;
    ReleaseSRWLockExclusive(&s.callbacks);
}

inline void stop() noexcept {
    auto& s = state();
    std::lock_guard lock{s.administration};
    disable(s);
}

inline void tick(HMODULE backend, Provider provider) noexcept {
    auto& s = state();
    std::lock_guard lock{s.administration};
    try {
        if (!s.attempted) {
            s.attempted = true;
            const auto directory = checked::module_path(backend).parent_path();
            const auto path = directory / "wuwa-lgui-redirect.request.json";
            if (!std::filesystem::exists(path)) return;
            checked::require(std::filesystem::file_size(path) <= 4096, "Redirect request too large");
            std::ifstream input{path};
            const auto request = nlohmann::json::parse(input);
            checked::require(request.at("version") == 1 && request.at("enable").is_boolean(), "Expected version 1 and Boolean enable");
            if (!request.at("enable").get<bool>()) return;
            const auto mode = request.at("mode").get<std::string>();
            checked::require(mode == "register" || mode == "redirect", "Expected mode register or redirect");
            s.mode = mode == "redirect" ? Mode::redirect : Mode::register_only;
            checked::require(!std::filesystem::exists(directory / "wuwa-lgui-route.request.json") &&
                !std::filesystem::exists(directory / "wuwa-lgui-probe.request.json"), "Disarm other LGUI probes first");
            const auto executable = GetModuleHandleW(nullptr);
            checked::require(_wcsicmp(checked::module_path(executable).filename().c_str(), L"Client-Win64-Shipping.exe") == 0,
                "Unexpected executable");
            s.base = reinterpret_cast<uintptr_t>(executable);
            IMAGE_DOS_HEADER dos{};
            IMAGE_NT_HEADERS64 nt{};
            checked::require(checked::read(s.base, dos) && dos.e_magic == IMAGE_DOS_SIGNATURE &&
                dos.e_lfanew >= static_cast<LONG>(sizeof(dos)) && dos.e_lfanew < 0x100000 && checked::read_field(s.base, dos.e_lfanew, nt),
                "Cannot read executable PE headers");
            spdlog::info("[WuWaLguiRedirect] PE identity base={:x} timestamp={:x} image_size={} machine={:x} magic={:x}",
                s.base, nt.FileHeader.TimeDateStamp, nt.OptionalHeader.SizeOfImage, nt.FileHeader.Machine, nt.OptionalHeader.Magic);
            // Any image size of this build (Kuro launcher, Steam): the code ranges,
            // engine signatures and vtable checks below decide before any hook.
            // The reference build, or another build the self-port found every site of (WuWaSelfPort.hpp):
            // the code ranges, engine signatures and vtable checks below decide before any hook.
            checked::require(
                nt.Signature == IMAGE_NT_SIGNATURE && nt.FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64 &&
                nt.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
                wuwa_self_port::live().state != wuwa_self_port::State::unsupported &&
                nt.OptionalHeader.SizeOfImage != 0, "Game identity mismatch");
            checked::require(verify_code(compatibility::code_ranges, "hud"), "Inspected LGUI/graph code changed; hooks remain disabled");
            constexpr std::array<uintptr_t, 4> sites{setup_rva, pass_rva, wrap_rva, register_rva};
            // On 4.0 the ranges above already cover all four functions, byte for byte; the
            // signatures are the 3.7 bytes, found through the 3.7 self-port.
            for (size_t i = 0; i < sites.size() && !ui_reviewed_40(); ++i)
                checked::require(wuwa_self_port::code_matches(uint32_t(sites[i]), signatures[i]), "Engine signature mismatch");
            s.live.setup = ui_address(setup_rva);
            s.live.pass = ui_address(pass_rva);
            s.live.wrap = ui_address(wrap_rva);
            s.live.registration = ui_address(register_rva);
            s.live.graph_vtable = ui_address(graph_vtable_rva);
            s.live.pooled_vtable = ui_address(pooled_vtable_rva);
            s.live.release = ui_address(release_rva);
            s.live.addref = ui_address(addref_rva);
            uintptr_t release{}, addref{};
            checked::require(checked::read(s.live.pooled_vtable + 0x38, addref) && addref == s.live.addref &&
                checked::read(s.live.pooled_vtable + 0x40, release) &&
                release == s.live.release && checked::executable_site(release, 32, executable), "Pooled reference-counting vtable mismatch");
            HMODULE retained{};
            checked::require(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(&setup_callback), &retained) != 0, "Cannot retain redirect module");
            auto setup = safetyhook::InlineHook::create(reinterpret_cast<void*>(s.live.setup), &setup_callback,
                safetyhook::InlineHook::StartDisabled);
            checked::require(setup.has_value(), "Cannot create setup hook");
            s.setup = std::move(*setup);
            auto pass = safetyhook::MidHook::create(reinterpret_cast<void*>(s.live.pass), &pass_callback,
                safetyhook::MidHook::StartDisabled);
            checked::require(pass.has_value(), "Cannot create pass hook");
            s.pass = std::move(*pass);
            s.provider = provider;
            checked::require(s.pass.enable().has_value(), "Cannot enable pass hook");
            checked::require(s.setup.enable().has_value(), "Cannot enable setup hook");
            install_menu(s);
            install_viewport(s);
            // Fingerprints include the unmodified stage-0 execution body; do
            // this before installing its optional recording mid-hooks.
            if(request.value("repair_world_labels",false)) install_world_labels(s);
            if(request.value("record_stages",false)) install_stage0_probe(s);
            s.active.store(true, std::memory_order_release);
            spdlog::info("[WuWaLguiRedirect] installed mode={} base={:x} setup={:x} wrapper={:x} register={:x}",
                mode, s.base, setup_rva, wrap_rva, register_rva);
        }
        if (!s.setup) return;
        {
            // Full VR only: the stereo screen and mono theatre already see the window size.
            const auto target = s.provider ? s.provider() : wuwa_lgui_route::Target{};
            const bool route = s.active.load(std::memory_order_acquire) && s.mode == Mode::redirect && target.redirect_enabled;
            wuwa_lgui_viewport::update(route && target.full_vr_ui, route && target.full_vr_tall_ui, target.width, target.height);
        }
        const auto now = GetTickCount64();
        if (now - s.last_summary >= 5000) {
            s.last_summary = now;
            spdlog::info("[WuWaLguiRedirect] mode={} active={} calls={} registered={} redirected={} fitted={} capture_suppressed={} capture_pending={} no_target={} foreign_color={} depth_bound={} invalid={} exceptions={} source={:x} ui={:x} graph={:x} capture={:x}",
                s.mode == Mode::redirect ? "redirect" : "register", s.active.load(), s.calls.load(), s.registered.load(),
                s.redirected.load(), s.fitted.load(), s.capture_suppressed.load(), s.capture_pending.load(),
                s.no_target.load(), s.foreign_color.load(), s.depth_bound.load(), s.invalid.load(), s.callback_errors.load(),
                s.last_source.load(), s.last_ui.load(), s.last_graph.load(), s.last_capture.load());
            const auto target = s.provider ? s.provider() : wuwa_lgui_route::Target{};
            spdlog::info("[WuWaWorldLabels] installed={} enabled={} calls={} prepared={} unsupported_layout={} guard_skips={} caller_skips={} disabled_skips={} mode_skips={}",
                bool(s.world_setup), target.world_labels_enabled, s.world_calls.load(), s.world_prepared.load(),
                s.world_layout_skips.load(), s.world_guard_skips.load(), s.world_caller_skips.load(),
                s.world_disabled_skips.load(), s.world_mode_skips.load());
            spdlog::info("[WuWaLguiRedirect] menu_test enabled={} native_fix={} candidates={} redirected={} fitted={} "
                "eye_targets={:x}/{:x} capture_suppressed={} capture_pending={} eye_unknown={}",
                target.menu_redirect_enabled, target.native_stereo_fix, s.menu_candidates.load(), s.menu_redirected.load(),
                s.menu_fitted.load(), s.main_family_target.load(), s.capture_family_target.load(), s.menu_capture_suppressed.load(),
                s.menu_capture_pending.load(), s.menu_eye_unknown.load());
            {
                const auto& v = wuwa_lgui_viewport::state();
                const auto size = v.size.load(std::memory_order_relaxed);
                const auto pointer = v.pointer_size.load(std::memory_order_relaxed);
                const auto eye = v.eye_size.load(std::memory_order_relaxed);
                spdlog::info("[WuWaLguiViewport] installed={} size={}x{} rewrites={} pointer={}x{} pointer_rewrites={} input_rewrites={} "
                    "mouse={} mouse_rewrites={} eye={}x{} sites={:x} callers={:x} "
                    "by_caller={},{},{},{},{},{},{},{},{}", v.installed.load(),
                    size >> 32, size & 0xffffffffu, v.rewrites.load(std::memory_order_relaxed),
                    pointer >> 32, pointer & 0xffffffffu, v.pointer_rewrites.load(std::memory_order_relaxed),
                    v.input_rewrites.load(std::memory_order_relaxed), ((v.sites.load() >> 7) & 1u) != 0,
                    v.mouse_rewrites.load(std::memory_order_relaxed), eye >> 32, eye & 0xffffffffu, v.sites.load(),
                    v.caller_mask.load(), v.callers[0].load(), v.callers[1].load(), v.callers[2].load(), v.callers[3].load(),
                    v.callers[4].load(), v.callers[5].load(), v.callers[6].load(), v.callers[7].load(), v.callers[8].load());
            }
            spdlog::info("[WuWaLguiRedirect] stage3 ready={} calls={} empty={} redirected={} fitted={} capture_suppressed={} capture_pending={}",
                s.menu_ready.load(), s.stage3_calls.load(), s.stage3_empty.load(), s.stage3_redirected.load(), s.stage3_fitted.load(),
                s.stage3_capture_suppressed.load(), s.stage3_capture_pending.load());
            if (s.invalid.load() != 0) {
                spdlog::info("[WuWaLguiRedirect] rejected graph={} view={} wrap={} release={} registration={} pass_storage={} pass_rect={} pass_write={}",
                    s.invalid_graph.load(), s.invalid_view.load(), s.invalid_wrap.load(), s.invalid_release.load(),
                    s.invalid_registration.load(), s.invalid_pass_storage.load(), s.invalid_pass_rect.load(), s.invalid_pass_write.load());
                spdlog::info("[WuWaLguiRedirect] rejected_graph unreadable_object={} other_vtable={} unreadable_rhi={} null_rhi={}",
                    s.graph_rejections[static_cast<size_t>(GraphStatus::unreadable_object)].load(),
                    s.graph_rejections[static_cast<size_t>(GraphStatus::other_vtable)].load(),
                    s.graph_rejections[static_cast<size_t>(GraphStatus::unreadable_rhi)].load(),
                    s.graph_rejections[static_cast<size_t>(GraphStatus::null_rhi)].load());
                // Only targets that were rejected again since the last summary.
                std::lock_guard rejected{s.rejected_mutex};
                for (size_t i = 0; i < s.rejected_target_count; ++i) {
                    auto& entry = s.rejected_targets[i];
                    if (entry.count == entry.logged) continue;
                    spdlog::info("[WuWaLguiRedirect] rejected_target total={} new={} {}",
                        entry.count, entry.count - entry.logged, entry.text);
                    entry.logged = entry.count;
                }
            }
        }
    } catch (const std::exception& error) {
        disable(s);
        try { spdlog::error("[WuWaLguiRedirect] rejected: {}", error.what()); } catch (...) {}
    } catch (...) { disable(s); }
}
} // namespace wuwa_lgui_redirect
