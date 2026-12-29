#pragma once

// "Save changes for next time" (WuWa VR menu, Menu page; this launch only).
// Off: Framework::save_config writes nothing, so what is tried now lasts until
// the game closes. The menu saves once before it turns this off, so changes made
// until then are kept; turning it back on saves the current settings within
// about two seconds (WuWaAutoSave.hpp).
#include <atomic>

namespace wuwa_config_save {
inline std::atomic<bool> paused{false};
} // namespace wuwa_config_save
