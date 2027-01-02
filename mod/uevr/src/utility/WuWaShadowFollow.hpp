#pragma once
// The hook of WuWaShadowFollow40.hpp: the second eye renews its distant shadow layers together with the first eye.
// Installed once, on game 4.0 only, when the reviewed code is there; otherwise the game is left alone. The setting
// WuWaStereo_SyncEyeShadows turns the change on and off while the game runs; the counters keep running either way, so a
// test can compare both.
#include <array>
#include <atomic>
#include <mutex>
#include <nlohmann/json.hpp>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>

#include "WuWaLguiProbe.hpp"
#include "WuWaSelfPort.hpp"
#include "WuWaShadowFollow40.hpp"

namespace wuwa_shadow_follow {
namespace checked = wuwa_lgui_probe::detail;
inline std::once_flag install_once;
inline std::atomic<int> install_result{}; // 0 not tried, 1 hooked, -1 refused
inline std::atomic<bool> stereo_on{}, follow_on{};
inline std::atomic<uint64_t> refused{};
inline safetyhook::MidHook hook{};
inline std::mutex lock; // the render thread's own; the status reader takes it for a copy
inline Follower follower{};

template<class T> T field(uintptr_t address) { return *reinterpret_cast<const T*>(address); }

inline void callback(safetyhook::Context& c) noexcept {
    if (!stereo_on.load(std::memory_order_relaxed)) return;
    if (c.rcx != c.rdi + layer_flag) { refused.fetch_add(1, std::memory_order_relaxed); return; }
    const auto key = field<uint32_t>(c.rsp + stack_key);
    if (key_eye(key) > 1 || (key & key_special)) return; // the two main eyes only
    const auto flag = reinterpret_cast<uint8_t*>(c.rcx);
    const auto family = field<uintptr_t>(c.r15);
    if (!family) return;
    const Call call{field<uint64_t>(c.rsp + stack_scene), field<uint32_t>(c.rsp + stack_light), key & key_layer,
        key_eye(key), field<uint32_t>(family + family_frame), *flag != 0,
        field<uint64_t>(c.rdi + layer_size) != field<uint64_t>(c.rbx)};
    const std::unique_lock guard{lock, std::try_to_lock};
    if (!guard) { refused.fetch_add(1, std::memory_order_relaxed); return; }
    switch (follower.decide(call, follow_on.load(std::memory_order_relaxed))) {
    case Act::renew: *flag = 1; break;
    case Act::wait: *flag = 0; break;
    case Act::keep: break;
    }
}

inline bool install() {
    std::call_once(install_once, [] {
        install_result = -1;
        const auto module = GetModuleHandleW(nullptr);
        const auto base = reinterpret_cast<uintptr_t>(module);
        const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(module)->e_lfanew);
        const auto image_size = nt->OptionalHeader.SizeOfImage;
        const auto& build = wuwa_self_port::build40();
        if (!build.family()) return; // another game version keeps its shadows as they are
        const auto place = locate(build, [&](uint32_t rva, std::span<uint8_t> out) {
            return uint64_t(rva) + out.size() <= image_size && checked::executable_site(base + rva, out.size(), module) &&
                checked::guarded_copy(out.data(), reinterpret_cast<const void*>(base + rva), out.size());
        });
        if (!place) {
            spdlog::error("[WuWaShadowFollow] the shadow store differs from the reviewed 4.0 code; each eye keeps its own shadow timing");
            return;
        }
        auto created = safetyhook::MidHook::create(reinterpret_cast<void*>(base + *place), &callback);
        if (!created) {
            spdlog::error("[WuWaShadowFollow] could not hook the shadow store at {:x}", base + *place);
            return;
        }
        hook = std::move(*created);
        install_result = 1;
        spdlog::info("[WuWaShadowFollow] shadow store hooked at {:x}; distant shadows renew in both eyes together", base + *place);
    });
    return install_result.load() == 1;
}

// Game thread, every frame.
inline void configure(bool stereo, bool follow) {
    if (stereo && !install()) return;
    stereo_on.store(stereo, std::memory_order_relaxed);
    if (stereo && follow_on.exchange(follow, std::memory_order_relaxed) != follow)
        spdlog::info("[WuWaShadowFollow] {}", follow ? "the second eye follows the first" : "off; each eye decides for itself");
}

inline nlohmann::json status() {
    std::array<Count, 16> counts{};
    { const std::lock_guard guard{lock}; counts = follower.counts; }
    auto layers = nlohmann::json::array();
    for (size_t i = 0; i < counts.size(); ++i) {
        const auto& n = counts[i];
        if (n.pairs || n.alone) layers.push_back({{"layer", i}, {"pairs", n.pairs}, {"renewed", n.renewed}, {"differed", n.differed},
            {"apart", n.apart}, {"made_renew", n.made_renew}, {"made_wait", n.made_wait}, {"alone", n.alone}});
    }
    return {{"installed", install_result.load()}, {"stereo", stereo_on.load()}, {"follow", follow_on.load()},
        {"refused", refused.load()}, {"layers", layers}};
}
} // namespace wuwa_shadow_follow
