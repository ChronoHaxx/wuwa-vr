#pragma once
#include <optional>

namespace wuwa_stereo {
// These are existing UEVR options. The comparison changes no camera, HUD,
// resolution, controller, engine CVar, or Windows runtime setting.
struct Settings {
    int method{};
    int synchronized_method{};
    bool native_fix{};
    bool extreme_compatibility{};
    bool operator==(const Settings&) const = default;
};

class Comparison {
public:
    enum class Choice { native, separate_eyes };

    Settings select(Settings current, Choice choice) {
        if (!saved) saved = current;
        current.method = choice == Choice::native ? 0 : 1;
        // Skip Draw reuses one game tick for the eye pair. Native Stereo Fix
        // and Extreme Compatibility would obscure which renderer is selected.
        if (choice == Choice::separate_eyes) current.synchronized_method = 1;
        // Native is the working baseline, and that is native with its fix: without it the scenery matches between the
        // eyes and the characters don't (issue 18). Until 4.0.1 this button, the way out, left the fix off.
        current.native_fix = choice == Choice::native;
        current.extreme_compatibility = false;
        return current;
    }

    bool pending() const { return saved.has_value(); }
    std::optional<Settings> restore() {
        const auto result = saved;
        saved.reset();
        return result;
    }

private:
    std::optional<Settings> saved;
};
} // namespace wuwa_stereo
