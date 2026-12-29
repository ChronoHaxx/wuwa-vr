#include "../mod/uevr/src/utility/WuWaAutoSave.hpp"
#include "../mod/uevr/src/utility/WuWaSettingsFile.hpp"
#include "../mod/uevr/src/utility/WuWaSettingsReset.hpp"
#include <iostream>
#include <thread>
using namespace wuwa_settings_file;
namespace fs = std::filesystem;
namespace {
int checks{}, failed{};
void check(bool ok, const char* what) { ++checks; if (!ok) { ++failed; std::cout << "FAILED " << what << "\n"; } }
void write(const fs::path& path, const std::string& text) { std::ofstream{path, std::ios::binary | std::ios::trunc} << text; }
std::string text(const fs::path& path) { std::ifstream f{path, std::ios::binary}; return {std::istreambuf_iterator<char>{f}, {}}; }
std::string get(const fs::path& path, const char* key) { auto v = load(path, Backup::use).values; return v.count(key) ? v[key] : "-"; }

// Framework::save_changes and save_config, without a game: 90 frames a second on a made-up clock.
struct Session {
    fs::path file;
    Values settings;
    wuwa_auto_save::Watch watch;
    wuwa_auto_save::Clock::time_point now{std::chrono::hours{1}};
    int saves{};
    Values to_save() {
        auto values = settings;
        check(wuwa_auto_save::temporary().put_own(values, wuwa_auto_save::temporary().version()), "nothing else changes it here");
        return values;
    }
    void save_config() { auto values = to_save(); watch.saving(values); if (!save(file, values, Backup::use, {}, 1)) watch.failed(); ++saves; }
    void play(int milliseconds) {
        for (int t = 0; t < milliseconds; t += 11, now += std::chrono::milliseconds{11})
            if (watch.time_to_look(now) && watch.look(to_save())) save_config();
    }
};
void changes_are_saved(const fs::path& file) {
    Session game{file, {{"FirstUp", "9.000000"}, {"UI_Distance", "3.100000"}}};
    game.settings["FirstUp"] = "8.000000";
    game.play(5000);
    check(game.saves == 0 && !fs::exists(file), "nothing is saved before the first save: these may be defaults");
    game.settings["FirstUp"] = "9.000000";
    game.save_config();
    game.play(60000);
    check(game.saves == 1, "no save without a change");

    // L3 + Y held for five seconds, then the game is killed at different moments.
    game.settings["FirstUp"] = "14.500000";
    game.play(2100);
    check(get(file, "FirstUp") == "14.500000", "a change is in the file within about two seconds");
    const int before = game.saves;
    for (int i = 0; i < 50; ++i) { game.settings["FirstUp"] = std::to_string(15.0f + i); game.play(100); }
    check(game.saves > before && game.saves <= before + 5, "a value that keeps moving is saved on the way, and not at every look");
    game.play(2100);
    check(get(file, "FirstUp") == "64.000000", "and where it stopped");
    game.settings["FirstUp"] = "1.000000";
    check(game.watch.unsaved(game.to_save()), "closing the game right after a change: it still has to be saved");
    game.settings["FirstUp"] = "64.000000";
    check(!game.watch.unsaved(game.to_save()), "back where it was: nothing to save");

    // Another program holds the file: tried again later, not every second.
    HANDLE held = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    game.settings["FirstUp"] = "20.000000";
    const int failed_from = game.saves;
    game.play(20000);
    check(game.saves == failed_from + 1 && game.watch.unsaved(game.to_save()), "a save that failed still counts as unsaved");
    CloseHandle(held);
    game.play(15000);
    check(get(file, "FirstUp") == "20.000000", "and is tried again");

    // The menu HUD, or a step of a test plan: UI_Distance is 1.4 for a while.
    auto& temporary = wuwa_auto_save::temporary();
    auto& distance = game.settings["UI_Distance"];
    const auto read = [&] { return distance; };
    const auto for_a_while = [&](const char* value) { temporary.hold("UI_Distance", read, [&] { distance = value; }); };
    for_a_while("1.400000");
    game.settings["FirstUp"] = "21.000000";
    game.play(3000);
    game.save_config(); // the menu opens
    check(distance == "1.400000" && get(file, "UI_Distance") == "3.100000" && get(file, "FirstUp") == "21.000000",
        "a value set for a while is used, but the player's own is the saved one");
    for_a_while("1.000000");
    game.save_config();
    check(get(file, "UI_Distance") == "3.100000", "a second one keeps the player's own too");
    temporary.write("UI_Distance", [&] { distance = "3.100000"; });
    game.play(3000);
    check(get(file, "UI_Distance") == "3.100000", "put back");
    distance = "1.000000";
    game.play(3000);
    check(get(file, "UI_Distance") == "1.000000", "the same value chosen by the player afterwards is theirs");
    distance = "3.100000";
    for_a_while("1.400000");
    distance = "2.700000"; // a slider writes the value itself
    game.play(3000);
    check(get(file, "UI_Distance") == "2.700000", "a change by the player while it lasts is theirs");
    distance = "1.400000";
    game.play(3000);
    check(get(file, "UI_Distance") == "1.400000", "also when they then choose the very same value");
    temporary.hold("UI_Distance", read, [&] { distance = "0.500000"; }, "3.300000");
    game.play(3000);
    check(get(file, "UI_Distance") == "3.300000", "a test plan names the player's own value itself");
    temporary.write("UI_Distance", [&] { distance = "3.300000"; });
    auto collected = game.settings;
    const auto version = temporary.version();
    for_a_while("1.400000");
    check(!temporary.put_own(collected, version) && collected.at("UI_Distance") == "3.300000", "a change while the values are collected: collect again");
    temporary.write("UI_Distance", [&] { distance = "3.300000"; });
}
// WuWaControlsComponent::on_config_save: the camera (0 to 3; 2 is the freecam) while a test plan has its own.
void camera_of_a_test_plan(const fs::path& file) {
    auto& temporary = wuwa_auto_save::temporary();
    std::string camera = "0", before_free = "0";
    const auto saved = [&] {
        Values values{{"Camera", camera}};
        if (const auto own = temporary.own("Camera", camera)) {
            if (*own == "2") temporary.change_own("Camera", before_free);
        } else if (camera != "2") before_free = camera;
        else values["Camera"] = before_free;
        check(temporary.put_own(values, temporary.version()) && save(file, values, Backup::use), "saved");
        return get(file, "Camera");
    };
    const auto step = [&](const char* value) { temporary.hold("Camera", [&] { return camera; }, [&] { camera = value; }); };
    check(saved() == "0", "the player's camera");
    step("3");
    check(saved() == "0", "a step with another camera");
    step("2");
    check(camera == "2" && saved() == "0", "then a step in the freecam: the player's camera is still the saved one");
    step("1");
    check(saved() == "0", "and the next step");
    temporary.write("Camera", [&] { camera = "0"; });
    check(saved() == "0", "after the plan");
    camera = "1";
    check(saved() == "1", "the player's next camera");
    camera = "2";
    check(saved() == "1", "the player's freecam is saved as the camera before it");
    step("3");
    check(saved() == "1", "a step while the player is in the freecam: not the freecam, and not the step's");
    temporary.write("Camera", [&] { camera = "2"; });
    check(saved() == "1", "back in the freecam after the plan");
}
void reset_can_be_undone(const fs::path& folder) {
    using namespace wuwa_settings_reset;
    std::tm time{};
    time.tm_year = 126; time.tm_mon = 11; time.tm_mday = 28; time.tm_hour = 15; time.tm_min = 30;
    const Values mine{{"FirstUp", "14.500000"}, {"UI_Distance", "3.250000"}}, defaults{{"FirstUp", "0.000000"}, {"UI_Distance", "2.000000"}};
    write(folder / "config-before.txt", "A=1\r\n");
    write(folder / "config-before-reset-notadate-123456.txt", "A=1\r\n");
    check(copies(folder).empty(), "no copies yet");
    check(!keep(folder, {}, time) && copies(folder).empty(), "no copy of nothing");
    check(keep(folder, mine, time), "before a reset the settings are kept");
    auto found = copies(folder);
    check(found.size() == 1 && found[0].when == "2026-12-28 15:30" && load(found[0].path, Backup::ignore).values == mine, "whole, with the time");
    check(keep(folder, defaults, time) && copies(folder).size() == 2, "two in one second: both kept");
    time.tm_sec = 9;
    check(keep(folder, {{"FirstUp", "1.000000"}}, time), "a third one in the same minute");
    found = copies(folder);
    check(found.size() == 3 && found[0].when == "2026-12-28 15:30:09" && found[2].when == "2026-12-28 15:30:00", "two of the same minute can be told apart");
    fs::remove(found[0].path);
    time.tm_sec = 0;
    for (int i = 0; i < 8; ++i) { ++time.tm_min; check(keep(folder, i % 2 ? defaults : mine, time), "back and forth"); }
    check(copies(folder).size() == 2, "the same settings are kept once");
    check(load(copies(folder)[0].path, Backup::ignore).values == defaults && load(copies(folder)[1].path, Backup::ignore).values == mine, "the newest first");
    for (int i = 0; i < 8; ++i) { ++time.tm_min; check(keep(folder, {{"FirstUp", std::to_string(i)}}, time), "eight more"); }
    found = copies(folder);
    check(found.size() == copies_kept && load(found[0].path, Backup::ignore).values.at("FirstUp") == "7", "five are kept, the newest ones");
    check(fs::exists(folder / "config-before.txt") && fs::exists(folder / "config-before-reset-notadate-123456.txt"), "other files are left alone");
    check(!keep(folder / "not there", mine, time), "a folder that cannot be written: the reset must not go on");
}
}
// Child process: saves without end until it is killed.
int save_for_ever(const fs::path& file) {
    for (int n = 1;; ++n) {
        Values values;
        for (int i = 0; i < 300; ++i) values["Setting_" + std::to_string(i)] = std::to_string(n) + ".000000";
        save(file, values, Backup::use);
    }
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 3 && std::wstring{argv[1]} == L"child") return save_for_ever(argv[2]);
    // A folder as under a Windows user name with letters outside the PC's own code page.
    const auto folder = fs::temp_directory_path() / (L"wuwa-settings-\u6D4B\u8BD5-\u03A9-" + std::to_wstring(GetCurrentProcessId()));
    fs::create_directories(folder);
    const auto file = folder / L"config.txt", spare = folder / L"config.txt.bak", temporary = folder / L"config.txt.new";

    check(load(file, Backup::use).state == State::missing, "no file yet");
    check(save(file, {{"A", "1"}, {"B", "x=y"}}, Backup::use), "first save");
    check(text(file) == "A=1\r\nB=x=y\r\n", "same format as before");
    check(!fs::exists(spare) && !fs::exists(temporary), "nothing left beside the first save");

    write(file, "\xEF\xBB\xBF" "A=1\nNewer_Setting=7\r\n# note\r\nEmpty=\r\nB=2\r\n");
    check(save(file, {{"A", "5"}}, Backup::use), "save over a file edited by hand");
    check(get(file, "A") == "5" && get(file, "Newer_Setting") == "7" && get(file, "B") == "2", "settings this version does not know are kept");
    check(text(spare).find("A=1") != std::string::npos, "the previous file is the backup");

    check(save(file, {{"A", "5"}}, Backup::use, {"B"}) && get(file, "B") == "-", "a text setting that was emptied goes away");

    // The game dies while saving: the new file is cut off, the real one is untouched.
    const auto before = text(file);
    write(temporary, "A=");
    check(load(file, Backup::use).values.at("A") == "5" && text(file) == before, "a cut-off save does not matter");
    check(save(file, {{"A", "6"}}, Backup::use) && get(file, "A") == "6" && !fs::exists(temporary), "and the next save works");

    // Power cut: the file is there but holds nothing.
    write(file, "");
    auto loaded = load(file, Backup::use);
    check(loaded.from_backup && loaded.values.at("A") == "5" && loaded.values.at("Newer_Setting") == "7", "an empty file is read from its backup");
    check(save(file, {{"A", "8"}}, Backup::use) && get(file, "Newer_Setting") == "7", "and a save brings the rest back");
    write(file, std::string(4096, '\0'));
    check(load(file, Backup::use).from_backup, "a file of zeros too");
    check(load(file, Backup::ignore).state == State::blank && load(file, Backup::ignore).values.empty(), "an empty cvars file stays empty");

    // Notepad leaves no line break after the last line: what the player typed or took out stays that way.
    write(spare, "A=5\r\nHeight=14.500000\r\nNewer_Setting=7\r\n");
    write(file, "A=6\r\nHeight=20");
    loaded = load(file, Backup::use);
    check(!loaded.from_backup && loaded.values.size() == 2 && loaded.values.at("Height") == "20", "a hand edit without a last line break wins over the backup");
    write(file, "A=8\r\nB=2\r\nNewer_Setting=7\r\n");
    write(spare, "A=5\r\nB=2\r\nNewer_Setting=7\r\n");

    // Deleting the file is how players reset it.
    fs::remove(file);
    check(load(file, Backup::use).state == State::missing && load(file, Backup::use).values.empty(), "a deleted file is not brought back");

    // Another program holds the file.
    write(file, "A=9\r\nC=3\r\n");
    HANDLE held = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    check(load(file, Backup::use, 2).state == State::unreadable, "a locked file is not an empty one");
    check(!save(file, {{"A", "0"}}, Backup::use), "and is not saved over");
    CloseHandle(held);
    check(get(file, "A") == "9" && get(file, "C") == "3" && !fs::exists(temporary), "its settings are all still there");
    held = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); // readable, but not replaceable
    check(!save(file, {{"A", "0"}}, Backup::use), "a file that cannot be replaced: the save says so");
    CloseHandle(held);
    check(get(file, "A") == "9" && get(file, "C") == "3" && !fs::exists(temporary), "and nothing is lost");

    // Another program reads the file for a moment, as a virus scanner does: the save waits for it.
    held = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    std::thread reader{[&] { Sleep(60); CloseHandle(held); }};
    check(save(file, {{"A", "10"}}, Backup::use, {}, 100), "a short reader does not make a save fail");
    reader.join();
    check(get(file, "A") == "10" && get(file, "C") == "3", "and it is saved");

    // The menu's saves: written in the background, the newest values win, and a read waits for them.
    held = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    std::atomic<int> saves{};
    const auto asked = GetTickCount64();
    for (int i = 0; i < 50; ++i) save_later(file, {{"A", std::to_string(i)}}, Backup::use, {}, [&](bool ok) { saves += ok; });
    check(GetTickCount64() - asked < 100, "asking for a save does not wait for the file");
    check(!finish(std::chrono::milliseconds{50}), "it is still waiting for the reader");
    CloseHandle(held);
    check(finish() && get(file, "A") == "49" && get(file, "C") == "3", "then the newest values are there");
    check(saves >= 1 && saves <= 50 && !fs::exists(temporary), "values that were overtaken are not written");
    check(finish(std::chrono::milliseconds{0}), "nothing waiting: no wait");

    // Two savers of one file, each with its own setting (the graphics variables): neither is lost while one waits.
    held = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    save_later(file, {{"first", "1"}}, Backup::ignore); // this one may be the one being written
    Sleep(30);
    save_later(file, {{"r.One", "1"}, {"both", "old"}, {"Text", "x"}}, Backup::ignore);
    save_later(file, {{"r.Two", "2"}, {"both", "new"}}, Backup::ignore, {"Text", "C"});
    save_later(file, {{"C", "4"}}, Backup::ignore);
    CloseHandle(held);
    check(finish() && get(file, "first") == "1" && get(file, "r.One") == "1" && get(file, "r.Two") == "2", "each saver's setting is there");
    check(get(file, "both") == "new" && get(file, "Text") == "-" && get(file, "C") == "4", "the newest word on each setting counts");
    check(save(file, {{"C", "3"}}, Backup::use, {"first", "r.One", "r.Two", "both"}), "back to before");
    check(save(file, {{"A", "10"}}, Backup::use), "back to ten");

    // Nothing changed: no write, and the backup stays what it was before the last change.
    const auto kept = text(spare);
    const auto time = fs::last_write_time(file);
    check(save(file, {{"A", "10"}}, Backup::use) && text(spare) == kept && fs::last_write_time(file) == time, "a save without a change writes nothing");

    // The player made the file read-only: it stays as it is, and the menu does not hang on it.
    SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_READONLY);
    const auto started = GetTickCount64();
    check(!save(file, {{"A", "11"}}, Backup::use) && GetTickCount64() - started < 150 && get(file, "A") == "10", "a read-only file");
    SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_NORMAL);
    SetFileAttributesW(spare.c_str(), FILE_ATTRIBUTE_READONLY);
    check(save(file, {{"A", "11"}}, Backup::use) && get(spare, "A") == "10", "a read-only backup is renewed");
    check(save(file, {{"A", "10"}}, Backup::use), "back to ten again");

    // The game is killed while it saves, 40 times at different moments: the file is always there, and whole.
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const auto target = folder / L"killed.txt";
    int damaged = 0;
    for (int i = 0; i < 40; ++i) {
        std::wstring command = L"\"" + std::wstring{self} + L"\" child \"" + target.wstring() + L"\"";
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(self, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) { ++damaged; break; }
        while (!fs::exists(target)) Sleep(1);
        Sleep(15 + (i * 7) % 23);
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, INFINITE);
        CloseHandle(process.hProcess);
        CloseHandle(process.hThread);
        Values values;
        if (read_one(target, values) != State::ok || values.size() != 300) ++damaged;
    }
    check(damaged == 0, "killed while saving: the file is there and whole every time");

    // Many saves in a row.
    for (int i = 0; i < 200; ++i) check(save(file, {{"A", std::to_string(i)}, {"Long", std::string(i, 'x') + "."}}, Backup::use) && get(file, "A") == std::to_string(i), "repeated saves");
    const auto begin = GetTickCount64();
    for (int i = 0; i < 100; ++i) save(file, {{"A", std::to_string(1000 + i)}, {"Long", std::string(9000, 'x')}}, Backup::use);
    std::cout << "one save takes about " << (GetTickCount64() - begin) / 100.0 << " ms\n";
    fs::create_directories(folder / "changes");
    changes_are_saved(folder / "changes" / "config.txt");
    camera_of_a_test_plan(folder / "changes" / "camera.txt");
    fs::create_directories(folder / "reset");
    reset_can_be_undone(folder / "reset");
    fs::remove_all(folder);
    std::cout << (failed ? "FAIL: " : "PASS: ") << checks - failed << "/" << checks << " settings file checks\n";
    return failed != 0;
}
