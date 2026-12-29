// The two renderer buttons of the classic window: native is the way out of a broken view, so it has to give the renderer
// the mod is supplied with. Without Native Stereo Fix the characters differ between the eyes and the scenery does not.
// Build: cl /nologo /std:c++20 /EHsc dev/test_stereo_comparison.cpp
#include "../mod/uevr/src/utility/WuWaStereoComparison.hpp"
#include <cstdio>

int main() {
    using namespace wuwa_stereo;
    using Choice = Comparison::Choice;
    const Settings supplied{0, 1, true, false};
    int failed{};
    const auto check = [&](bool good, const char* what) { std::printf("%s %s\n", good ? "PASS" : "FAIL", what); failed += !good; };
    const Settings broken[] = {{1, 1, false, false}, {2, 0, true, false}, {0, 1, false, false}, {0, 1, true, true}, supplied};
    for (const auto& from : broken) {
        Comparison comparison;
        const auto now = comparison.select(from, Choice::native);
        check(now.method == supplied.method && now.native_fix && !now.extreme_compatibility, "native gives the supplied renderer");
        check(comparison.restore() == from && !comparison.pending(), "restore gives back what was there");
    }
    Comparison comparison;
    const auto separate = comparison.select(supplied, Choice::separate_eyes);
    check(separate.method == 1 && separate.synchronized_method == 1 && !separate.native_fix, "separate eyes stays as it was");
    check(comparison.select(separate, Choice::native) == supplied && comparison.restore() == supplied, "there and back");
    return failed != 0;
}
