#include "../mod/uevr/src/utility/WuWaViewDetailPolicy.hpp"
#include <cstdlib>
#include <iostream>
#include <vector>

using namespace wuwa_view_detail;
namespace {
int checks{};
void check(bool value, const char* message) {
    ++checks;
    if (!value) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
bool about(float a, float b) { return std::abs(a - b) < 0.002f; }
struct FakeIO {
    Sample value{1, 0.7f, 0, L"0.699999988"};
    bool available{true}, ignore_writes{};
    int reads{};
    std::vector<std::wstring> writes;
    std::optional<Sample> read() { ++reads; return available ? std::optional<Sample>{value} : std::nullopt; }
    void write(const Sample& expected, const std::wstring& text) {
        check(expected.identity == value.identity && expected.value == value.value, "write used a changed variable/value");
        writes.push_back(text);
        if (!ignore_writes) set(std::stof(text));
    }
    void set(float v) { value.value = v; value.integer = static_cast<int32_t>(v); value.text = std::to_wstring(v); }
};
}
int main() {
    // The simulator's eye (P00 0.8702, P11 1.0025, from the game log) against 75 degrees at 16:9.
    const auto ratio = size_ratio(0.8702f, 1.0025f);
    check(ratio && about(*ratio, 0.4327f), "simulator eye ratio");
    check(about(*size_ratio(1.303f, flat_size()), 1.f), "the flat view must change nothing");
    check(*size_ratio(3.f, 5.f) == 1.f, "a narrower view must not lower detail");
    check(*size_ratio(0.1f, 0.1f) == min_ratio, "a very wide view must stop at the limit");
    check(!size_ratio(0.f, 0.f) && !size_ratio(NAN, 1.f) && !size_ratio(1.f, INFINITY), "an unusable projection gave a ratio");

    float r = 0.4327f; bool ready = true;
    const auto want = [&](float game) -> std::optional<float> { return ready ? std::optional<float>{game * r} : std::nullopt; };
    {
        Policy p; FakeIO io;
        p.tick(false, true, false, 0, io, want); check(io.reads == 0 && p.status().code == Code::Off, "off touched the variable");
        p.tick(true, false, false, 0, io, want); check(io.reads == 0 && p.status().code == Code::Waiting, "screens touched the variable");
        p.tick(true, true, true, 0, io, want); check(io.reads == 0 && p.status().code == Code::TestActive, "a comparison did not defer");
        ready = false; p.tick(true, true, false, 0, io, want);
        check(io.writes.empty() && !p.status().owned && p.status().code == Code::Waiting, "wrote before the projection was known");
        ready = true; p.tick(true, true, false, 1000, io, want);
        check(about(io.value.value, 0.3029f) && p.status().code == Code::Applied, "did not apply the ratio");
        p.tick(true, true, false, 2000, io, want); check(io.writes.size() == 1, "steady state wrote again");
        r = 0.4350f; p.tick(true, true, false, 3000, io, want); check(io.writes.size() == 1, "tiny drift wrote again");
        r = 0.60f; p.tick(true, true, false, 4000, io, want);
        check(about(io.value.value, 0.42f) && p.status().original->value == 0.7f, "a new projection must scale the game's value, not ours");
        ready = false; p.tick(true, true, false, 5000, io, want); check(io.writes.size() == 2 && p.status().owned, "a missing projection must keep the last value");
        ready = true; p.tick(true, false, false, 6000, io, want);
        check(about(io.value.value, 0.7f) && p.status().code == Code::Restored && !p.status().owned, "leaving full VR did not restore");
        p.tick(true, true, false, 7000, io, want); p.tick(false, true, false, 8000, io, want);
        check(about(io.value.value, 0.7f) && !p.status().owned, "switching off did not restore");
        r = 0.4327f;
    }
    { // The game changes its quality setting: follow it, and restore the new value later.
        Policy p; FakeIO io; p.tick(true, true, false, 0, io, want); io.set(1.f);
        p.tick(true, true, false, 1000, io, want); check(about(io.value.value, 0.4327f) && p.status().readopts == 1, "a new game value was not followed");
        p.tick(false, true, false, 2000, io, want); check(about(io.value.value, 1.f), "the new game value was not restored");
    }
    { // A fight with the game ends with the game's value.
        Policy p; FakeIO io; p.tick(true, true, false, 0, io, want);
        for (int i = 1; i <= 7; ++i) { io.set(1.f); p.tick(true, true, false, i * 1000, io, want); }
        check(p.status().blocked && !p.status().owned && io.value.value == 1.f && p.status().code == Code::GameKeepsChanging, "did not leave the setting to the game");
    }
    { // Failures stop, and keep what is needed to put things back.
        Policy p; FakeIO io; io.available = false; p.tick(true, true, false, 0, io, want); check(p.status().code == Code::Unavailable && p.status().blocked, "missing variable");
        Policy q; FakeIO io2; io2.ignore_writes = true; q.tick(true, true, false, 0, io2, want); check(q.status().code == Code::ApplyFailed && !q.status().owned, "ignored write");
        Policy s; FakeIO io3; s.tick(true, true, false, 0, io3, want); io3.ignore_writes = true; s.tick(false, true, false, 1000, io3, want);
        check(s.status().code == Code::RestoreFailed && s.status().original->value == 0.7f, "a failed restore lost the game's value");
        Policy t; FakeIO io4; t.tick(true, true, false, 0, io4, want); io4.value.identity = 2; const auto n = io4.writes.size(); t.tick(false, true, false, 1000, io4, want);
        check(t.status().code == Code::PointerChanged && io4.writes.size() == n, "wrote through a changed variable");
    }
    { // The hidden-object check: an integer setting held at 1.
        const auto one = [](float) -> std::optional<float> { return 1.f; };
        Policy p; FakeIO io; io.value = {1, 0.f, 0, L"0"}; p.tick(true, true, false, 0, io, one);
        check(io.writes.size() == 1 && io.writes[0] == L"1" && p.status().owned, "method 1 was not written as an integer");
        p.tick(false, true, false, 1000, io, one); check(io.writes.back() == L"0" && io.value.value == 0.f, "method 0 was not restored");
        Policy q; FakeIO io2; io2.value = {1, 1.f, 1, L"1"}; q.tick(true, true, false, 0, io2, one); q.tick(false, true, false, 1000, io2, one);
        check(io2.writes.empty() && q.status().code == Code::Restored, "a value already right was written");
    }
    std::cout << "view detail: " << checks << " checks passed\n";
}
