#pragma once
// The reviewed 3.8 build (PE 0x6ae17e03) and its siblings; see WuWaReviewedBuild.hpp.
#include "WuWaReviewedBuild.hpp"

namespace wuwa_build_38 {
inline constexpr uint32_t timestamp = 0x6ae17e03;
using Build = wuwa_reviewed::Build<timestamp>;
} // namespace wuwa_build_38
