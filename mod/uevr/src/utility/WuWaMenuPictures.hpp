#pragma once

// Small moving pictures that show what a setting does (owner, 28 Dec 2026: pictures instead of the long text at the
// bottom, "which i doubt anyone read"). Drawn live, so they cost no files and every option can have one.
#include <string>
#include <string_view>
#include <vector>

struct ImDrawList;
struct ImFont;
struct ImVec2;

namespace wuwa_pictures {
bool known(std::string_view id);
std::vector<std::string_view> all();

// One option's picture in its frame, with the option's name on it: bright and in gold when it is the one in use, darker when
// it is not; plain where nothing is in use (before and after).
enum class Mark { other, in_use, plain };
// The preview's sheets show dozens of pictures at once: none of them waits for its turn. The menu shows four at most.
inline bool all_at_once{};
// first, second: the name on two lines, for a long one. False: it had to be cut.
// option: the choice's number, 0 or 1 for a switch, and for a slider 0 to 1 between its ends. s: pixels per design unit.
bool draw(ImDrawList* list, ImFont* font, ImVec2 min, ImVec2 max, std::string_view id, float option, const std::string& name,
    const std::string& first, const std::string& second, Mark mark, double time, float s);
}
