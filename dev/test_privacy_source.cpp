// Finding the texts that show the player ID (WuWaPrivacy.hpp), with a made-up game: no engine, no game files. Offline.
#include "../mod/uevr/src/utility/WuWaPrivacy.hpp"
#include <cstdio>
#include <map>
#include <set>
#include <vector>
using namespace wuwa_privacy;

static int passed{}, failed{};
#define CHECK(what) ((what) ? ++passed : (++failed, std::printf("FAILED line %d: %s\n", __LINE__, #what)))

struct Text { std::wstring name, text; bool hud{}; };
struct Game {
    std::map<void*, Text> texts;
    size_t reads{}, lists{};
    bool exists(void* o) const { return texts.contains(o); }
    std::wstring name(void* o) { ++reads; return texts.at(o).name; }
    std::wstring text(void* o) { ++reads; return texts.at(o).text; }
    bool in_hud_view(void* o) const { return texts.at(o).hud; }
    std::vector<void*> all() { ++lists; std::vector<void*> v; for (auto& [o, t] : texts) v.push_back(o); return v; }
};
static void* at(size_t n) { return reinterpret_cast<void*>(0x10000 + n * 0x100); }
template <class F> static bool has(const F& f, size_t n, Place place) {
    for (const auto& t : f.targets()) if (t.object == at(n)) return t.place == place;
    return false;
}

int main() {
    CHECK(id_in(L"User ID: 123456789") == L"123456789");
    CHECK(id_in(L"UID123456789 Lv. 60") == L"123456789");
    CHECK(id_in(L"Lv. 123456").empty() && id_in(L"").empty());
    CHECK(named(L"TxtUid", L"txtuid") && named(L"TxtUID", L"txtuid") && named(L"UiD", L"uid"));
    CHECK(!named(L"TxtUIDs", L"txtuid") && !named(L"GUID", L"uid") && !named(L"", L"uid"));

    const int text_class{}, other_class{}, base_class{};
    const std::vector<const int*> text_of{&text_class, &base_class}, other_of{&other_class, &base_class};
    NewTexts made;
    made.offer(at(1), text_of);
    CHECK(made.take().empty()); // the class is not known yet
    made.watch(&text_class);
    made.offer(at(1), other_of);
    made.offer(at(2), text_of);
    CHECK(made.take() == std::vector<void*>{at(2)} && made.take().empty());

    Game game;
    for (size_t i = 0; i < 1000; ++i) game.texts[at(i)] = {L"Txt", L"Quest " + std::to_wstring(i)};
    Finder<Game> finder;
    uint64_t now = 100000;
    auto run = [&](int ticks, bool on = true, bool menus = true) {
        bool changed{};
        for (int i = 0; i < ticks; ++i) changed |= finder.tick(game, made, now += 11, on, menus);
        return changed;
    };

    // The HUD's ID was there before the plugin looked: the sweep finds it within four ticks, and reads no more than
    // 256 texts in any of them.
    game.texts[at(700)] = {L"UID", L"User ID: 912345678", true};
    CHECK(run(4) && has(finder, 700, Place::hud));
    CHECK(!run(20));
    game.reads = 0; run(1);
    CHECK(game.reads <= 4 + 2 * 256);

    // The ESC menu opens: its ID row is known in the same tick, before the game has written the ID into it.
    game.texts[at(2000)] = {L"TxtUID", L""};
    game.texts[at(2001)] = {L"TxtName", L"Rover"};
    made.offer(at(2000), text_of); made.offer(at(2001), text_of);
    CHECK(run(1) && has(finder, 2000, Place::menu));
    CHECK(finder.targets().size() == 2);
    game.texts[at(2000)].text = L"UID: 912345678";
    CHECK(!run(3) && has(finder, 2000, Place::menu));

    // Other screens: the friends list and photo mode (TxtUid), the character showcase (UiD).
    game.texts[at(2002)] = {L"TxtUid", L"912345678"};
    game.texts[at(2003)] = {L"UiD", L"912345678"};
    made.offer(at(2002), text_of); made.offer(at(2003), text_of);
    CHECK(run(1) && has(finder, 2002, Place::menu) && has(finder, 2003, Place::menu));

    // A screen nobody knew about, with the ID in a text of any name, among 1500 other new ones.
    for (size_t i = 3000; i < 4500; ++i) { game.texts[at(i)] = {L"Txt", L"Reward"}; made.offer(at(i), text_of); }
    run(1);
    game.texts[at(4000)].text = L"Player 912345678 joined";
    CHECK(run(7) && has(finder, 4000, Place::menu));
    // Another player's number, or a score, is not our ID.
    game.texts[at(4001)].text = L"Player 512345678 joined";
    game.texts[at(4002)].text = L"Score 9123456780000";
    CHECK((run(8), !has(finder, 4001, Place::menu) && !has(finder, 4002, Place::menu)));
    // The list item is used for something else: it leaves the list, so the script shows it again.
    game.texts[at(4000)].text = L"Player 512345678 joined";
    CHECK(run(1) && !has(finder, 4000, Place::menu));

    // Long after its text was made, by the slow sweep alone.
    now += 60000; run(30);
    game.texts[at(10)].text = L"912345678";
    CHECK(run(600) && has(finder, 10, Place::menu));

    // The menu closes: its texts are gone, and a new object at the same place is looked at afresh.
    game.texts.erase(at(2000));
    CHECK(run(1) && !has(finder, 2000, Place::menu));
    game.texts[at(2000)] = {L"TxtTitle", L"Settings"};
    made.offer(at(2000), text_of);
    run(10);
    CHECK(!has(finder, 2000, Place::menu));

    // "Also in menus" off: the HUD only. On again: back within a sweep.
    CHECK(run(1, true, false) && finder.targets().size() == 1 && has(finder, 700, Place::hud));
    run(600);
    CHECK(has(finder, 2002, Place::menu) && has(finder, 2003, Place::menu));

    // Off: nothing is listed. On: the HUD's ID is back within four ticks.
    CHECK(run(1, false) && finder.targets().empty());
    CHECK(!run(5, false));
    CHECK((run(4 + int(game.texts.size() / 256)), has(finder, 700, Place::hud)));

    // Another account: the HUD shows another ID, and that is the one to look for.
    game.texts[at(700)].text = L"User ID: 755555555";
    game.texts[at(20)].text = L"755555555";
    CHECK(run(600) && has(finder, 20, Place::menu) && !has(finder, 10, Place::menu));

    // A HUD text seen before the game put it into its view is a menu text at first, and the HUD's right after.
    Game login; Finder<Game> second; NewTexts none;
    login.texts[at(1)] = {L"UID", L"", false};
    second.tick(login, none, 1, true, true);
    CHECK(has(second, 1, Place::menu));
    login.texts[at(1)].hud = true;
    CHECK(second.tick(login, none, 2, true, true) && has(second, 1, Place::hud));

    // Confirmed only while the script keeps saying so.
    Confirmed hidden;
    CHECK(!hidden.recent(9000));
    hidden.report(true, 10000); hidden.report(false, 10500);
    CHECK(hidden.recent(10500) && hidden.recent(14999) && !hidden.recent(15000));
    hidden.report(true, 20000);
    CHECK(hidden.recent(20001) && hidden.recent(19999));

    std::printf("player ID texts: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
