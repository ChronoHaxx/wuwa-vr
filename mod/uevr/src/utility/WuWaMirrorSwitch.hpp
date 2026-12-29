#pragma once
// The floor mirror of the character screen (Resonators) freezes on some tabs in full VR. Every mirror picture of a map
// starts behind one switch: BeginRenderingViewFamily (4.0 0x459b510) skips them all while r.Kuro.EnablePlanarReflection
// is 0 or less, and a mirror that stays listed then keeps its last picture. Who sets it is not in the game's program
// (its scripts can), and no log ever held its value, so this is the likely cause and not a proven one (25 Dec 2026).
// While that screen is open this logs the switch beside what the mirror does, and turns it on again when the game had it
// on before. It is set with the priority of the last change, so it is not refused and never outranks a later change by
// the game, such as a player turning mirrors off.
#include <sdk/CVar.hpp>
#include <sdk/ConsoleManager.hpp>
#include <spdlog/spdlog.h>
#include "WuWaMirrorSwitchPolicy.hpp"
#include "WuWaReflectionCapture.hpp"

namespace wuwa_mirror_switch {
inline Keeper keeper{}; // all of this: game thread only
inline sdk::IConsoleVariable* variable{};
inline uint64_t next_ms{};
inline uint32_t lines{};
inline bool missing{};

// Who changed the variable last, as the engine keeps it (the top byte of the flags). Code priority when that field does
// not look like flags.
inline uint32_t last_priority(sdk::IConsoleVariable* var) {
    const auto flags = static_cast<sdk::FConsoleVariableBase*>(var)->flags;
    return plausible_flags(flags) ? flags & 0xff000000 : 0x08000000;
}

// Game thread, every engine tick.
inline void tick(bool allowed, bool character_screen) {
    const auto now = GetTickCount64();
    if (!allowed || missing || now < next_ms) return;
    try {
        if (variable == nullptr) {
            const auto manager = sdk::FConsoleManager::get();
            if (manager == nullptr) return;
            auto* object = manager->find(L"r.Kuro.EnablePlanarReflection");
            if (object == nullptr || object->AsCommand() != nullptr) {
                missing = true;
                spdlog::info("[WuWaMirror] r.Kuro.EnablePlanarReflection not found; mirrors are left to the game");
                return;
            }
            variable = static_cast<sdk::IConsoleVariable*>(object);
        }
        const auto step = keeper.step(now, {character_screen, variable->GetFloat(),
            wuwa_reflection_capture::calls.load(), wuwa_reflection_capture::refresh_calls.load()});
        next_ms = now + keeper.interval();
        if (step.turn_on) {
            const auto priority = last_priority(variable);
            variable->Set(L"1", priority);
            if (keeper.writes() == 1 || keeper.writes() == most_writes)
                spdlog::info("[WuWaMirror] the game turned mirrors off on the character screen (priority {:x}); {} (#{}{})", priority >> 24,
                    variable->GetFloat() > 0.f ? "turned on again" : "turning them on was refused", keeper.writes(),
                    keeper.writes() == most_writes ? ", giving up until the screen opens again" : "");
        }
        if (step.report && lines < 60) {
            ++lines;
            spdlog::info("[WuWaMirror] character screen: mirrors {}, new pictures {}, drawn {}", step.report->on ? "on" : "off",
                step.report->built ? "yes" : "no", step.report->drawn ? "yes" : "no");
        }
    } catch (...) { missing = true; }
}
} // namespace wuwa_mirror_switch
