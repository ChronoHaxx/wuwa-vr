#pragma once
// Detail distance and hidden-object check for VR's wide view. Why: WuWaViewDetailPolicy.hpp.
#include <atomic>
#include <mutex>
#include <windows.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>
#include "WuWaRimSuppression.hpp"
#include "WuWaViewDetailPolicy.hpp"

namespace wuwa_view_detail {
// Game thread owns policy and IO. Other threads copy only the cached status.
struct Setting {
    const char* name;
    const wchar_t* wname;
    Policy policy{};
    std::mutex status_mutex{};
    Status cached{};
    std::atomic<bool> owned{};
    uint64_t last_observed_ms{};
    bool last_wanted{}, last_eligible{}, last_conflict{};
    Code last_logged{Code::Off};
    float last_target{};

    // Every game tick; a change of state is handled at once, a steady one is looked at once a second.
    template<class Want> void tick(bool wanted, bool eligible, bool conflict, Want&& want) {
        const auto now = GetTickCount64();
        const bool transition = wanted != last_wanted || eligible != last_eligible || conflict != last_conflict;
        last_wanted = wanted; last_eligible = eligible; last_conflict = conflict;
        if (!transition && last_observed_ms && now >= last_observed_ms && now - last_observed_ms < 1000) return;
        last_observed_ms = now;
        wuwa_rim::ConsoleIO io{wname};
        policy.tick(wanted, eligible, conflict, now, io, want);
        const auto& s = policy.status();
        owned.store(s.owned, std::memory_order_relaxed);
        if (s.code != last_logged || (s.owned && s.target != last_target)) {
            last_logged = s.code; last_target = s.target;
            if (s.code != Code::Off && s.code != Code::Waiting)
                spdlog::info("[WuWaDetail] {} {}{}", name, message(s.code),
                    s.original ? fmt::format(" (game {:.4g}, now {:.4g})", s.original->value, s.target) : std::string{});
        }
        std::scoped_lock lock{status_mutex}; cached = s;
    }
    Status status() { std::scoped_lock lock{status_mutex}; return cached; }
    nlohmann::json diagnostic() {
        const auto s = status();
        nlohmann::json result{{"requested",s.requested},{"eligible",s.eligible},{"owned",s.owned},
            {"blocked",s.blocked},{"status",message(s.code)},{"variable",name},{"target",s.target},{"readopts",s.readopts}};
        if (s.original) result["original"] = s.original->value;
        return result;
    }
};
inline Setting distance{"r.StaticMeshLODDistanceScale", L"r.StaticMeshLODDistanceScale"};
inline Setting hidden_check{"r.HZBOcclusion", L"r.HZBOcclusion"};
// One centre per shadow layer, kept for both eyes: WuWaViewDetailPolicy.hpp, 3.
inline Setting shadow_centres{"r.Shadow.EnableCSMStable", L"r.Shadow.EnableCSMStable"};
// While true, VR.cpp leaves r.HZBOcclusion alone.
inline bool holds_hidden_check() { return hidden_check.owned.load(std::memory_order_relaxed); }
inline nlohmann::json diagnostic_status() {
    return {{"distance", distance.diagnostic()}, {"hidden_check", hidden_check.diagnostic()},
        {"shadow_centres", shadow_centres.diagnostic()}};
}
} // namespace wuwa_view_detail
