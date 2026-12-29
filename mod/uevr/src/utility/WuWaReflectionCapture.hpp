#pragma once
#include "WuWaCodeCheck.hpp"
#include "WuWaReflectionProjection.hpp"
#include "WuWaReflectionHistory.hpp"
#include <mutex>

namespace wuwa_reflection_capture {
namespace memory = wuwa_lgui_probe::detail;
using Json = nlohmann::json;
inline std::mutex control;
inline std::atomic<bool> enabled{}, faulted{};
inline std::atomic<uint64_t> calls{}, applied{}, skipped{}, applied_tick{}, skipped_tick{};
inline std::array<std::atomic<uint64_t>, static_cast<size_t>(wuwa_reflection_projection::Skip::count)> skips{};
inline std::atomic<double> last_misfit{};
inline bool attempted{};
inline safetyhook::MidHook* hook{};
inline std::array<safetyhook::MidHook*,3> history_hooks{};
inline uintptr_t factory_caller{};
inline const wuwa_reflection_projection::Layout* layout{&wuwa_reflection_projection::layout_37}; // set before the hooks exist
inline bool game_40{};
// 4.0 maps that use the game's shared mirror: left alone, counted so a log can show it.
inline std::atomic<uint64_t> shared_mirror_calls{}, shared_mirror_tick{}, next_log_ms{}, logged_calls{};
inline std::atomic<uint64_t> history_calls{}, history_selected{}, history_skipped{}, refresh_calls{}, refreshed{}, refresh_skipped{};
inline HMODULE retained_backend{};
inline std::string error;

class EyeScope {
public:
    EyeScope(const void* view, uint32_t ordinal, bool requested) : previous{wuwa_reflection_history::current} {
        auto& eye=wuwa_reflection_history::current;
        eye={};
        uintptr_t state{};
        if (requested && enabled.load() && !faulted.load() && ordinal<2 &&
            memory::read_field(uintptr_t(view),8,state) && state) eye={state,0,ordinal,true};
    }
    ~EyeScope() { wuwa_reflection_history::current=previous; }
    EyeScope(const EyeScope&)=delete;
    EyeScope& operator=(const EyeScope&)=delete;
private:
    wuwa_reflection_history::Eye previous;
};

// The output is a freshly produced 64-byte matrix on this callback's stack.
// Validate the whole writable span and original bytes before a single copy.
inline bool apply(const wuwa_reflection_projection::Plan& p) noexcept {
    const auto at = p.output;
    if (!at || at > UINTPTR_MAX-sizeof(p.before)) return false;
    MEMORY_BASIC_INFORMATION region{};
    if (VirtualQuery(reinterpret_cast<void*>(at),&region,sizeof(region)) != sizeof(region) ||
        region.State != MEM_COMMIT || (region.Protect & PAGE_GUARD) ||
        (region.Protect & 0xff) != PAGE_READWRITE || at < uintptr_t(region.BaseAddress) ||
        at-uintptr_t(region.BaseAddress) > region.RegionSize ||
        sizeof(p.before) > region.RegionSize-(at-uintptr_t(region.BaseAddress))) return false;
    __try {
        if (std::memcmp(reinterpret_cast<const void*>(at),p.before.data(),sizeof(p.before)) != 0) return false;
        std::memcpy(reinterpret_cast<void*>(at),p.after.data(),sizeof(p.after));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

inline void skip(const wuwa_reflection_projection::Reason& reason) noexcept {
    ++skipped;
    skipped_tick = GetTickCount64();
    if (reason.skip == wuwa_reflection_projection::Skip::count) return;
    ++skips[static_cast<size_t>(reason.skip)];
    last_misfit = reason.value;
}
// "pass=12 other_mirror=1257 (last 0)": which check left how many mirrors alone, and the last value that did not fit.
inline std::string skip_report() {
    std::string out;
    for (size_t i = 0; i < skips.size(); ++i)
        if (const auto n = skips[i].load()) out += (out.empty() ? "" : " ") + std::string{wuwa_reflection_projection::skip_names[i]} + "=" + std::to_string(n);
    return out.empty() ? "none" : out + " (last " + std::to_string(last_misfit.load()) + ")";
}

inline void callback(safetyhook::Context& c) noexcept {
    if (!enabled.load(std::memory_order_relaxed) || faulted.load()) return;
    const auto last_error = GetLastError();
    try {
        ++calls;
        auto& eye=wuwa_reflection_history::current;
        eye.component=0;
        const auto read=[](uintptr_t at,auto& out){return memory::read(at,out);};
        // Verified prologue in both versions: rbp = current rsp+0x100.
        // 3.7: r12 renderer, rdi view, rbx view-array byte offset, r14 component, output rbp+0x450.
        // 4.0: [rbp+0x28] renderer, rbx view, r14 byte offset, r13 component, output rbp+0x3e0.
        // NSF has one view, so the byte offset must be zero.
        const bool frame=c.rsp <= UINTPTR_MAX-0x590 && c.rbp == c.rsp+0x100;
        uintptr_t renderer=c.r12;
        wuwa_reflection_projection::Reason reason{};
        if (!frame || (game_40 ? c.r14 : c.rbx) != 0 || (game_40 && !memory::read(c.rbp+0x28,renderer))) skip({wuwa_reflection_projection::Skip::frame,double(game_40 ? c.r14 : c.rbx)});
        else if (const auto p = wuwa_reflection_projection::plan(*layout,renderer,game_40 ? c.rbx : c.rdi,
            game_40 ? c.r13 : c.r14,c.rbp+(game_40 ? 0x3e0 : 0x450),read,&reason)) {
            if (apply(*p)) {
                ++applied; applied_tick=GetTickCount64();
                if (eye.active && eye.main_state==p->state) eye.component=game_40 ? c.r13 : c.r14;
            }
            else faulted = true;
        } else skip(reason);
    } catch (...) { faulted = true; }
    SetLastError(last_error);
}

inline void select_history(safetyhook::Context& c) noexcept {
    if (!enabled.load(std::memory_order_relaxed) || faulted.load()) return;
    const auto last_error=GetLastError();
    try {
        ++history_calls;
        if (c.rcx==c.r12 && wuwa_reflection_history::accepts_factory(*layout,wuwa_reflection_history::current,
            c.rcx,c.rbp,c.rsp,factory_caller,c.rdx,
            [](uintptr_t at,auto& value){return memory::read(at,value);})) {
            // Change only the GetViewState argument, not the loop/view index.
            // The game's component grows/owns/frees its own state array.
            c.rdx=wuwa_reflection_history::current.ordinal;
            ++history_selected;
        } else ++history_skipped;
    } catch (...) { faulted=true; }
    SetLastError(last_error);
}
inline void refresh(safetyhook::Context& c,uintptr_t main,uintptr_t capture,uintptr_t proxy,uintptr_t plane) noexcept {
    if (!enabled.load(std::memory_order_relaxed) || faulted.load()) return;
    const auto last_error=GetLastError();
    try {
        ++refresh_calls;
        if (wuwa_reflection_projection::shared_mirror(*layout,main,[](uintptr_t at,auto& value){return memory::read(at,value);})) {
            ++shared_mirror_calls; shared_mirror_tick=GetTickCount64();
        }
        // Verified CMP count,1: only the equality case is missing from the
        // engine's existing multi-view mirror refresh. Preserve every other flag.
        else if ((c.rflags & (0x40|0x80|0x800))==0x40 &&
            wuwa_reflection_history::needs_single_view_refresh(*layout,main,capture,proxy,plane,
                [](uintptr_t at,auto& value){return memory::read(at,value);})) {
            c.rflags &= ~uintptr_t{0x40};
            ++refreshed;
        } else ++refresh_skipped;
    } catch (...) { faulted=true; }
    SetLastError(last_error);
}
inline void refresh_deferred(safetyhook::Context& c) noexcept {
    if (game_40) refresh(c,c.rdi,c.r13,c.r15,c.r14); else refresh(c,c.r15,c.rsi,c.r12,c.r13);
}
inline void refresh_mobile(safetyhook::Context& c) noexcept { refresh(c,c.r14,c.rbx,c.r13,c.r12); }

inline void configure(bool requested) noexcept {
    if (!requested) { enabled = false; return; }
    if (faulted.load()) return;
    if (enabled.load()) {
        const auto now=GetTickCount64(), seen=calls.load()+refresh_calls.load();
        if (now>=next_log_ms.load() && seen!=logged_calls.load()) {
            next_log_ms=now+30000; logged_calls=seen;
            try {
                spdlog::info("[WuWaReflectionCapture] captures={} corrected={} skipped={} eye_histories={} refreshes={} refreshed={} shared_mirror={} left_alone: {}",
                    calls.load(),applied.load(),skipped.load(),history_selected.load(),refresh_calls.load(),refreshed.load(),shared_mirror_calls.load(),skip_report());
            } catch (...) {}
        }
        return;
    }
    const std::lock_guard lock{control};
    if (attempted) {
        if (hook && history_hooks[0] && history_hooks[1] && history_hooks[2]) enabled = true;
        return;
    }
    attempted = true;
    try {
        // Complete archived producer and both projection-helper stages. No
        // unverified address/layout fallback after a game update.
        constexpr std::array<wuwa_code_compatibility::Range,9> ranges{{
            {0x3d86450,8282,0x057f3ffc165d34d6ULL},
            {0x3f63d80,236,0x2601eed48466472aULL},
            {0x3f63e70,27,0x0e63f3701c79635fULL},
            {0x3f8a200,6334,0xd51fba1853c26e41ULL},
            {0x4fe5fa0,293,0x488a2aa1b097afe6ULL},
            {0x3d884b0,1285,0xb03f1bcee2a88a25ULL},
            {0x3d889c0,2853,0x10fa026d2bc45191ULL},
            {0x54e9480,188,0x3b3e235d5c144105ULL},
            {0x54e9540,5681,0xb7fc844380e92582ULL}}};
        wuwa_code_check::verify_portable("Custom reflection capture projection",ranges);
        game_40=wuwa_self_port::build40().family();
        layout=game_40 ? &wuwa_reflection_projection::layout_40 : &wuwa_reflection_projection::layout_37;
        factory_caller=wuwa_code_check::live_address(0x3d87c23);
        const auto projection_site=wuwa_code_check::live_address(0x3d8781d);
        const std::array<uintptr_t,3> sites{wuwa_code_check::live_address(0x3f8a510),
            wuwa_code_check::live_address(0x3d88d4d),wuwa_code_check::live_address(0x3d8870f)};
        memory::require(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
            reinterpret_cast<LPCWSTR>(&callback),&retained_backend) != 0,"Cannot retain reflection capture backend");
        auto created = safetyhook::MidHook::create(reinterpret_cast<void*>(projection_site),
            callback,safetyhook::MidHook::StartDisabled);
        memory::require(created.has_value(),"Cannot create reflection capture projection hook");
        hook = new safetyhook::MidHook(std::move(*created));
        const std::array<safetyhook::MidHookFn,3> callbacks{select_history,refresh_deferred,refresh_mobile};
        for (size_t i=0;i<sites.size();++i) {
            auto next=safetyhook::MidHook::create(reinterpret_cast<void*>(sites[i]),
                callbacks[i],safetyhook::MidHook::StartDisabled);
            memory::require(next.has_value(),"Cannot create reflection history/pose hook");
            history_hooks[i]=new safetyhook::MidHook(std::move(*next));
        }
        memory::require(hook->enable().has_value(),"Cannot enable reflection capture projection hook");
        for (auto* next:history_hooks)
            memory::require(next->enable().has_value(),"Cannot enable reflection history/pose hook");
        enabled = true;
        spdlog::info("[WuWaReflectionCapture] correction ready ({})",game_40 ? "reviewed 4.0 code" : "3.7 code");
    } catch (const std::exception& e) { error = e.what(); faulted = true; }
    catch (...) { error = "Reflection capture initialization failed"; faulted = true; }
    if (faulted.load()) {
        enabled = false;
        if (hook) { try { (void)hook->disable(); } catch (...) {} }
        for (auto* next:history_hooks) if (next) { try { (void)next->disable(); } catch (...) {} }
        spdlog::error("[WuWaReflectionCapture] {}",error);
    }
}
// For the VR menu's live line: what the correction is doing here and now.
enum class Now { off, unverified, shared, corrected, other, none };
inline Now now() noexcept {
    const auto recent=[](const std::atomic<uint64_t>& tick) { const auto at=tick.load(); return at!=0 && GetTickCount64()-at<2000; };
    if (faulted.load()) return Now::unverified;
    if (!enabled.load()) return Now::off;
    return recent(applied_tick) ? Now::corrected : recent(shared_mirror_tick) ? Now::shared : recent(skipped_tick) ? Now::other : Now::none;
}
inline Json status() {
    const std::lock_guard lock{control};
    return {{"enabled",enabled.load()},{"faulted",faulted.load()},{"calls",calls.load()},
        {"applied",applied.load()},{"skipped",skipped.load()},{"left_alone",skip_report()},{"error",error},
        {"history_calls",history_calls.load()},{"history_selected",history_selected.load()},
        {"history_skipped",history_skipped.load()},{"refresh_calls",refresh_calls.load()},
        {"refreshed",refreshed.load()},{"refresh_skipped",refresh_skipped.load()},{"shared_mirror_calls",shared_mirror_calls.load()},
        {"shared_mirror_now",shared_mirror_tick.load()!=0 && GetTickCount64()-shared_mirror_tick.load()<2000},
        {"scope","NSF custom reflection: eye XY projection, component-owned separate histories and single-view mirror refresh"}};
}
inline void shutdown(bool process_exiting) noexcept {
    enabled = false;
    if (process_exiting) return;
    const std::lock_guard lock{control};
    // Keep the hook storage/module reference alive for any returning stub.
    faulted = true;
    if (hook) { try { (void)hook->disable(); } catch (...) {} }
    for (auto* next:history_hooks) if (next) { try { (void)next->disable(); } catch (...) {} }
}
} // namespace wuwa_reflection_capture
