#include "../mod/uevr/src/utility/WuWaTextLines.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
using namespace wuwa_text;
namespace {
int checks{}, failed{};
void check(bool ok, const std::string& what) { ++checks; if (!ok) { ++failed; std::cout << "FAILED " << what << "\n"; } }
float wide(const std::string& s) { // Latin 1, dense scripts 2
    float w{};
    for (size_t at = 0; at < s.size();) w += detail::dense(detail::decode(s, at)) ? 2.0f : 1.0f;
    return w;
}
std::string joined(const std::string& s, float width) {
    std::string out;
    for (const auto& line : lines(s, width, wide)) out += (out.empty() ? "" : "|") + line;
    return out;
}
std::string bare(const std::string& s) { std::string out; for (char c : s) if (c != ' ' && c != '\n') out += c; return out; }
void same(const std::string& s, float width, const std::string& want) {
    const auto got = joined(s, width);
    check(got == want, s + " @" + std::to_string(int(width)) + "\n  got  " + got + "\n  want " + want);
}
}
int main() {
    same("one two three four", 9, "one two|three|four");
    same("hold L3 + Y now", 8, "hold|L3 + Y|now");
    same("press Y / X here", 9, "press|Y / X|here");
    same("a line of 10 cm here", 12, "a line of|10 cm here");
    same("短く通知します。3 回通知すると", 20, "短く通知します。|3 回通知すると"); // the count stays with its number
    same("Vraiment quitter ?", 16, "Vraiment|quitter ?");
    same("first\nsecond part", 40, "first|second part");
    same("one two three four x", 18, "one two three|four x"); // no lone "x"
    same("键盘：Page Up、Page Down 和 Home。沿视线移动", 24, "键盘：Page Up、Page Down|和 Home。沿视线移动");
    same("按住左摇杆，然后按下。", 20, "按住左摇杆，然后按|下。"); // "。" never starts a line
    same("画面が動く前にカメラを戻す", 18, "画面が動く前に|カメラを戻す"); // not inside "カメラ"
    same("화면이 움직이기 전에", 7, "화면이|움직이기 전에"); // Korean at its spaces
    check(halves("one two three", wide) == std::pair<std::string, std::string>{"one two", "three"}, "halves at a space");
    check(halves("保持当前视图不变", wide) == std::pair<std::string, std::string>{"保持当前", "视图不变"}, "halves of a Chinese name");
    check(halves("今の表示のままにする", wide).first == "今の表示の", "halves of a Japanese name at a phrase");
    check(halves("Word", wide).second.empty(), "one word stays whole");
    const auto first = [](const std::string& text, const std::string& want) { const auto got = first_sentence(text); check(got == want, "first sentence: " + got); };
    first("How large the HUD appears. Its depth follows.", "How large the HUD appears.");
    first("In version 1.2.2 the layout was taller. It is back.", "In version 1.2.2 the layout was taller.");
    first("Faces the view forward, as L3 + A. The portal too.", "Faces the view forward, as L3 + A.");
    first("Schattiert Ecken, z. B. unter Felsen. Aus ist schneller.", "Schattiert Ecken, z. B. unter Felsen.");
    first("Rayons de lumi\u00e8re, p. ex. sous l'orage. Activ\u00e9.", "Rayons de lumi\u00e8re, p. ex. sous l'orage.");
    first("游戏的 HUD 有多大。菜单也一样。", "游戏的 HUD 有多大。");
    first("Black bars? In the settings, change it.", "Black bars?");
    first("No mark at all", "No mark at all");
    first("(Both of them.) Then more.", "(Both of them.)");
    // Every text of every language: nothing lost, no line too wide unless one piece is, no forbidden first or last mark.
    int texts{};
    for (const auto& file : std::filesystem::directory_iterator("mod/localization/wuwa")) {
        std::ifstream in(file.path(), std::ios::binary);
        std::string line;
        while (std::getline(in, line)) { // "key": "value",
            const auto colon = line.find("\": \"");
            const auto close = line.rfind('"');
            if (colon == std::string::npos || close <= colon + 4) continue;
            const auto value = line.substr(colon + 4, close - colon - 4);
            if (value.find('\\') != std::string::npos) continue;
            ++texts;
            for (const float width : {24.0f, 40.0f, 64.0f}) {
                std::string all;
                for (const auto& part : lines(value, width, wide)) {
                    all += part;
                    if (wide(part) > width) check(units(part).size() == 1, "too wide: " + part);
                    size_t at{};
                    const auto first = detail::decode(part, at);
                    check(all.size() == part.size() || !detail::not_first(first), "starts with a mark: " + part);
                }
                check(bare(all) == bare(value), "text lost: " + value);
            }
        }
    }
    std::cout << checks - failed << "/" << checks << " checks passed, " << texts << " texts\n";
    return failed ? 1 : 0;
}
