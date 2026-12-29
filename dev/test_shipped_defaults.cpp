// What "Default" means in the VR menu (WuWaShippedDefaults.hpp): the shipped value where there is a usable one.
#include "../mod/uevr/src/utility/WuWaShippedDefaults.hpp"
#include <cstdint>
#include <iostream>

int main() {
    using wuwa_shipped::value;
    const wuwa_shipped::Values shipped{{"UI_Y_Offset", "-0.462577"}, {"UI_Size", "1.800000"}, {"Motion", "2"}, {"Roll", "true"},
        {"Off", "false"}, {"Broken", "2.0x"}, {"Empty", ""}, {"Endless", "inf"}, {"None", "nan"}, {"Huge", "99999999999"}, {"Word", "yes"}};
    int failed = 0;
    const auto check = [&](bool ok, const char* what) { if (!ok) { ++failed; std::cout << "FAILED " << what << '\n'; } };
    check(value(shipped, "UI_Y_Offset", 0.0f) == -0.462577f, "a shipped number");
    check(value(shipped, "UI_Size", 2.0f) == 1.8f, "a shipped size");
    check(value<int32_t>(shipped, "Motion", 0) == 2, "a shipped choice");
    check(value(shipped, "Roll", false) && !value(shipped, "Off", true), "a shipped switch");
    check(value(shipped, "Missing", 1.5f) == 1.5f && value(shipped, "Missing", true) && value<int32_t>(shipped, "Missing", 4) == 4, "not in the file");
    check(value(shipped, "Broken", 3.0f) == 3.0f && value(shipped, "Empty", 3.0f) == 3.0f, "a damaged number");
    check(value(shipped, "Endless", 3.0f) == 3.0f && value(shipped, "None", 3.0f) == 3.0f, "not a finite number");
    check(value<int32_t>(shipped, "Huge", 7) == 7 && value<int32_t>(shipped, "UI_Size", 7) == 7, "not a whole number that fits");
    check(value(shipped, "Word", true) && !value(shipped, "Word", false), "a damaged switch");
    check(value({}, "UI_Size", 2.0f) == 2.0f, "no file");
    std::cout << (failed ? "shipped defaults: failed\n" : "shipped defaults: 10 checks passed\n");
    return failed ? 1 : 0;
}
