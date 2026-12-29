#pragma once
// The reviewed 4.0 build (PE 0x6b203acb, the Kuro client of 23 Dec 2026) and its siblings; see WuWaReviewedBuild.hpp.
#include "WuWaReviewedBuild.hpp"

namespace wuwa_build_40 {
inline constexpr uint32_t timestamp = 0x6b203acb;
using Build = wuwa_reviewed::Build<timestamp>;
} // namespace wuwa_build_40
