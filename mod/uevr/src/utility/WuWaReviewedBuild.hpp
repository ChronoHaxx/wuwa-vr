#pragma once
// How the running game build relates to one reviewed build (3.8: WuWaBuild38.hpp, 4.0: WuWaBuild40.hpp), for that
// build's reviewed tables (WuWaLgui38/40.hpp, WuWaRender38/40.hpp, WuWaGodRay40.hpp):
//  * reviewed: that exact build. Live RVAs as written; code must match the exact live hashes.
//  * sibling: another build of the same game version, such as another client (3.8: a player on PE 0x6ae17bd7,
//    16 Nov 2026) or a hotfix, in which that version's self-port table (WuWaSelfPortTable38/40.hpp) found that code.
//    RVAs come from map(); code must be unchanged apart from moved call/jump targets and RIP displacements
//    (unchanged()).
//  * anything else: the tables do not apply and the 3.7 self-port rules stay in charge.
// Pure (no Windows): WuWaSelfPort.hpp builds the live one; the tests build their own.
#include <cstdint>
#include <functional>
#include <optional>

namespace wuwa_reviewed {
template<uint32_t Reviewed>
struct Build {
    uint32_t timestamp{};
    std::function<std::optional<uint32_t>(uint32_t rva)> map;
    std::function<bool(uint32_t rva, uint32_t size, uint64_t hash)> unchanged;

    bool sibling() const { return map && unchanged; }
    bool reviewed() const { return !sibling() && timestamp == Reviewed; }
    bool family() const { return reviewed() || sibling(); }
    // The live RVA of a reviewed RVA, or nothing (another version, or that code was not found).
    std::optional<uint32_t> at(uint32_t rva) const {
        if (reviewed()) return rva;
        return sibling() ? map(rva) : std::nullopt;
    }
};
} // namespace wuwa_reviewed
