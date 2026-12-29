#pragma once

// Where a menu text may go to the next line, in the mod's ten languages. ImGui breaks at spaces only, so a Chinese or
// Japanese sentence with one Latin word in it came out ragged, and "L3 + Y" or a French " ?" could be split.
// Works on logical text (before right-to-left reordering) and measures through the caller, so it needs no ImGui.

#include <algorithm>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wuwa_text {
struct Unit {
    std::string text;
    bool space{};  // a space stands before it (dropped at the start of a line)
    bool good{};   // a natural place to break: at a space, after punctuation, or where a Japanese phrase starts
    bool newline{}; // starts a new line in the text itself
};

namespace detail {
inline char32_t decode(std::string_view text, size_t& at) {
    const auto byte = [&](size_t i) { return i < text.size() ? static_cast<unsigned char>(text[i]) : 0u; };
    const unsigned first = byte(at);
    const int more = first < 0xC0 ? 0 : first < 0xE0 ? 1 : first < 0xF0 ? 2 : 3;
    char32_t c = more == 0 ? first : first & (0x3Fu >> more);
    for (int i = 1; i <= more; ++i) c = (c << 6) | (byte(at + i) & 0x3Fu);
    at = (std::min)(at + more + 1, text.size());
    return c;
}
inline bool among(char32_t c, std::u32string_view set) { return c != 0 && set.find(c) != std::u32string_view::npos; }
inline bool hiragana(char32_t c) { return c >= 0x3041 && c <= 0x309F; }
inline bool katakana(char32_t c) { return (c >= 0x30A1 && c <= 0x30FF) || (c >= 0xFF66 && c <= 0xFF9F); }
// Scripts written without spaces. Korean is not one: it breaks at its spaces, like Latin text.
inline bool dense(char32_t c) { return (c >= 0x2E80 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF00 && c <= 0xFFEF); }
inline bool digit(char32_t c) { return c >= U'0' && c <= U'9'; }
// Never first on a line, and never last on one.
inline bool not_first(char32_t c) {
    return among(c, U"\u3001\u3002\uFF0C\uFF0E\uFF1A\uFF1B\uFF01\uFF1F\uFF09\u300D\u300F\u3011\u3009\u300B\u2026\u2025\u30FB\u30FC\u3005\uFF05\uFF0F"
        U"\u3041\u3043\u3045\u3047\u3049\u3063\u3083\u3085\u3087\u308E\u30A1\u30A3\u30A5\u30A7\u30A9\u30C3\u30E3\u30E5\u30E7\u30EE\u30F5\u30F6"
        U"\u201D\u2019.,:;!?)]%/+\u00BB\u060C\u061B\u061F\u00B0\u00D7");
}
inline bool not_last(char32_t c) { return among(c, U"\uFF08\u300C\u300E\u3010\u3008\u300A\u201C\u2018([+\u00AB\u00BF\u00A1"); }
inline bool stop(char32_t c) { return among(c, U"\u3001\u3002\uFF0C\uFF1A\uFF1B\uFF01\uFF1F\uFF09\u300D\u300F\u3011"); }
}

// The pieces that must stay whole, in order.
inline std::vector<Unit> units(std::string_view text) {
    using namespace detail;
    std::vector<Unit> out;
    Unit unit;
    char32_t before{};    // the last character that is not a space
    bool spaced{};
    size_t letters{};     // characters in this unit so far
    bool number{};        // this unit is a number so far
    const auto push = [&](bool space, bool good, bool newline) {
        if (!unit.text.empty() || unit.newline) out.push_back(unit);
        unit = Unit{{}, space, good, newline};
        letters = 0;
    };
    for (size_t at = 0; at < text.size();) {
        const size_t start = at;
        const auto c = decode(text, at);
        if (c == U'\n') { push(false, true, true); before = 0; spaced = false; continue; }
        if (c == U' ') { spaced = true; continue; }
        if (before != 0) {
            bool may{}, good{};
            if (spaced) {
                // A number keeps its unit ("2 m", "10 cm"): a word of up to two letters after it, or a counter ("3 回").
                bool unit_word = number && dense(c);
                if (number && !dense(c) && !digit(c)) {
                    size_t look = at, count = 1;
                    bool ended = look >= text.size();
                    while (!ended && count < 4) {
                        const auto next = decode(text, look);
                        if (next == U' ' || next == U'\n' || not_first(next)) ended = true;
                        else { ++count; ended = look >= text.size(); }
                    }
                    unit_word = ended && count <= 2;
                }
                may = !not_last(before) && before != U'/' && !not_first(c) && !unit_word; // "Y / X" stays together
                good = may;
            } else if (dense(before) || dense(c)) {
                may = !not_last(before) && !not_first(c) && !digit(before);
                good = may && (stop(before) || (hiragana(before) && !hiragana(c)));
            }
            if (may) push(spaced, good, false);
            else if (spaced) unit.text += ' ';
        } else if (spaced) unit.text += ' '; // an indent
        number = digit(c) || (number && letters > 0 && (c == U'.' || c == U','));
        unit.text.append(text.substr(start, at - start));
        ++letters;
        before = c;
        spaced = false;
    }
    if (!unit.text.empty() || unit.newline) out.push_back(unit);
    return out;
}

// Lines no wider than width. measure() returns the width of a piece of logical text.
inline std::vector<std::string> lines(std::string_view text, float width, const std::function<float(const std::string&)>& measure) {
    const auto parts = units(text);
    const bool japanese = [&] {
        for (size_t at = 0; at < text.size();) {
            const auto c = detail::decode(text, at);
            if (detail::hiragana(c) || detail::katakana(c)) return true;
        }
        return false;
    }();
    std::vector<float> wide(parts.size());
    for (size_t i = 0; i < parts.size(); ++i) wide[i] = measure(parts[i].text);
    const float gap = measure(" ");
    const auto span = [&](size_t from, size_t to) { // [from, to) on one line
        float w{};
        for (size_t i = from; i < to; ++i) w += wide[i] + (i > from && parts[i].space ? gap : 0.0f);
        return w;
    };
    std::vector<size_t> starts;
    for (size_t from = 0; from < parts.size();) {
        starts.push_back(from);
        size_t to = from + 1;
        float w = wide[from];
        while (to < parts.size() && !parts[to].newline) {
            const float next = w + wide[to] + (parts[to].space ? gap : 0.0f);
            if (next > width) break;
            w = next;
            ++to;
        }
        if (to < parts.size() && !parts[to].newline) {
            // Japanese: rather a little shorter than cut inside a word.
            if (japanese && !parts[to].good) {
                for (size_t back = to; back > from + 1 && span(from, back) > width * 0.72f; --back) {
                    if (parts[back].good) { to = back; break; }
                }
            }
            // No lone short piece on the last line.
            size_t end = to;
            while (end < parts.size() && !parts[end].newline) ++end;
            const float least = width * 0.12f, tail = span(to, end);
            if (tail < least) {
                for (size_t back = to - 1; back > from && span(from, back) > width * 0.6f; --back) {
                    if (japanese && !parts[back].good) continue;
                    if (span(back, end) >= least) { to = back; break; }
                }
            }
        }
        from = to;
    }
    std::vector<std::string> out;
    for (size_t i = 0; i < starts.size(); ++i) {
        std::string line;
        const size_t end = i + 1 < starts.size() ? starts[i + 1] : parts.size();
        for (size_t p = starts[i]; p < end; ++p) {
            if (p > starts[i] && parts[p].space) line += ' ';
            line += parts[p].text;
        }
        out.push_back(std::move(line));
    }
    return out;
}

// A name in two lines, the longer one as short as possible; the second is empty when it cannot be split. A natural
// place wins unless it makes the longer line much longer.
inline std::pair<std::string, std::string> halves(const std::string& text, const std::function<float(const std::string&)>& measure) {
    const auto parts = units(text);
    std::pair<std::string, std::string> best{text, {}}, natural = best;
    float least = measure(text), least_natural = least;
    for (size_t at = 1; at < parts.size(); ++at) {
        std::pair<std::string, std::string> two;
        for (size_t i = 0; i < parts.size(); ++i) {
            auto& half = i < at ? two.first : two.second;
            if (!half.empty() && parts[i].space) half += ' ';
            half += parts[i].text;
        }
        const float w = (std::max)(measure(two.first), measure(two.second));
        if (parts[at].good && w < least_natural) { least_natural = w; natural = two; }
        if (w < least) { least = w; best = std::move(two); }
    }
    return !natural.second.empty() && least_natural <= least * 1.3f ? natural : best;
}

// The first sentence of a text, with its mark: the short line above the menu's pictures. "z. B.", "p. ex.", "1.2.2" and an
// abbreviation before a small letter do not end it; "L3 + A." does.
inline std::string first_sentence(std::string_view text) {
    using namespace detail;
    std::vector<std::pair<char32_t, size_t>> marks; // each character and where it ends
    for (size_t at = 0; at < text.size();) { const char32_t c = decode(text, at); marks.push_back({c, at}); }
    const auto letter = [](char32_t c) { return c > 0x7F || (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z'); };
    for (size_t i = 0; i < marks.size(); ++i) {
        const char32_t c = marks[i].first;
        if (c == U'\n') return std::string{text.substr(0, marks[i].second - 1)};
        if (among(c, U"\u3002\uFF01\uFF1F")) return std::string{text.substr(0, marks[i].second)};
        if (!among(c, U".!?\u061F")) continue;
        size_t next = i + 1;
        while (next < marks.size() && among(marks[next].first, U")\"\u00BB\u201D\u2019")) ++next; // a closing mark belongs to it
        if (next < marks.size() && marks[next].first != U' ' && marks[next].first != U'\u00A0' && marks[next].first != U'\n') continue;
        size_t follows = next;
        while (follows < marks.size() && among(marks[follows].first, U" \u00A0")) ++follows;
        if (c == U'.' && follows < marks.size()) {
            const char32_t f = marks[follows].first;
            if ((f >= U'a' && f <= U'z') || (f >= 0x430 && f <= 0x45F) || (f >= 0xE0 && f <= 0xFE)) continue;
            size_t start = i;
            while (start > 0 && letter(marks[start - 1].first)) --start;
            const bool after_plus = start > 1 && marks[start - 1].first == U' ' && marks[start - 2].first == U'+';
            if (i - start == 1 && !after_plus) continue;
        }
        return std::string{text.substr(0, marks[next - 1].second)};
    }
    return std::string{text};
}
}
