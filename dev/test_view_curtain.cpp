#include "../mod/uevr/src/utility/WuWaViewCurtain.hpp"
#include <iostream>
using namespace wuwa_view_curtain;
namespace {
int checks{}, failed{};
void check(bool ok, const char* what) { ++checks; if (!ok) { ++failed; std::cout << "FAILED " << what << "\n"; } }
int hidden(Curtain& c, uint64_t from, int step_ms, int not_ready = 0) { // frames until something shows
    int n = 0;
    for (uint64_t t = from; n < 1000 && c.hides(n >= not_ready, t); t += step_ms) ++n;
    return n;
}
}
int main() {
    Curtain c;
    check(!c.hides(true, 0), "no switch: nothing is hidden");
    c.close(1000);
    check(hidden(c, 1000, 25) == 4, "four frames after the first ready one");
    check(!c.hides(true, 1200) && !c.hides(false, 1225), "then it stays open");
    c.close(5000);
    check(hidden(c, 5000, 25, 6) == 10, "frames without a picture do not count");
    c.close(9000);
    check(hidden(c, 9000, 25, 1000) == 16, "a picture that never comes: open again after 400 ms");
    c.close(20000);
    check(hidden(c, 20000, 150) == 3, "at 7 frames a second it opens after 400 ms too");
    c.close(30000); c.hides(true, 30000); c.hides(true, 30025); c.close(30050);
    check(hidden(c, 30050, 25) == 4, "a second switch starts it again");
    c.close(40000);
    int settling = 0;
    for (uint64_t t = 40000; c.settling; t += 25) { c.hides(true, t); ++settling; }
    check(settling == 8 && !c.left, "the HUD image is finished first for a few frames more");
    c.close(~0ull - 60);
    check(hidden(c, ~0ull - 60, 25) == 4, "the clock may wrap");
    std::cout << "view curtain: " << checks - failed << " of " << checks << " checks passed\n";
    return failed ? 1 : 0;
}
