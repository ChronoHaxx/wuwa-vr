#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Finds the texts in which the game shows the player ID, so that wuwa_uid_hide.lua can keep the game from drawing them.
//
// Until 4.0.0 black boxes covered the two known places when the hide was not confirmed. The box for the ESC menu's ID row
// followed every pop-up on that drawing path, so it also covered the start of a story "Summary" (owner, 28 Dec 2026), and
// no box covered the other screens. Game 4.0 has the ID on: the HUD (UiView_UID_Prefab, text UID), the ESC menu, the profile
// page, photo mode, the shop and an event's share card (TxtUID / TxtUid), the friends list (TxtUid) and the character
// showcase (UiD). No other text has such a name. Any other text is recognised by the ID's own digits.
//
// The game's texts are only read here, on the game thread. The digits are kept in memory only: never logged or saved.
namespace wuwa_privacy {
inline constexpr size_t shortest_id = 7; // digits in a row that count as an ID, as in wuwa_scene_log.lua

inline std::wstring_view id_in(std::wstring_view text) {
    size_t best_at{}, best{};
    for (size_t i = 0; i < text.size();) {
        if (text[i] < L'0' || text[i] > L'9') { ++i; continue; }
        const auto from = i;
        while (i < text.size() && text[i] >= L'0' && text[i] <= L'9') ++i;
        if (i - from > best) { best = i - from; best_at = from; }
    }
    return best >= shortest_id ? text.substr(best_at, best) : std::wstring_view{};
}

// ASCII only, any case; `lower` is written in small letters.
inline bool named(std::wstring_view name, std::wstring_view lower) {
    return name.size() == lower.size() && std::equal(name.begin(), name.end(), lower.begin(),
        [](wchar_t a, wchar_t b) { return (a >= L'A' && a <= L'Z' ? wchar_t(a + 32) : a) == b; });
}

// Texts the game has made since the last look. UObjectHook offers every new object, from any thread.
class NewTexts {
public:
    void watch(const void* text_class) { m_class.store(text_class, std::memory_order_release); }
    template <class Classes> void offer(void* object, const Classes& classes) {
        const auto wanted = m_class.load(std::memory_order_acquire);
        if (!wanted) return;
        for (const auto* c : classes) {
            if (static_cast<const void*>(c) != wanted) continue;
            std::scoped_lock lock{m_mutex};
            if (m_made.size() < 8192) m_made.push_back(object); // more than one screen ever makes; the sweep finds the rest
            return;
        }
    }
    std::vector<void*> take() {
        std::scoped_lock lock{m_mutex};
        return std::exchange(m_made, {});
    }
private:
    std::atomic<const void*> m_class{};
    std::mutex m_mutex;
    std::vector<void*> m_made;
};
inline NewTexts new_texts;

enum class Place : uint8_t { none, hud, menu };
struct Target { void* object{}; Place place{}; bool by_name{}; };

// Engine: exists(o), name(o) and text(o) (anything that converts to std::wstring_view), in_hud_view(o), all().
// tick() every game tick: a text made since the last tick is recognised by its name at once, before the game writes the ID
// into it. The digits are looked for in new texts for `watch_ms`, `step` texts a tick, and in all texts by a slow sweep.
template <class Engine> class Finder {
public:
    static constexpr uint64_t watch_ms = 5000, sweep_every_ms = 5000;
    static constexpr size_t step = 256, most_targets = 64;

    // on: hide at all. menus: also outside the HUD. Returns true when the list of targets changed.
    bool tick(Engine& engine, NewTexts& made, uint64_t now, bool on, bool menus) {
        const auto before = m_targets.size();
        bool changed{};
        auto fresh = made.take();
        if (!on) {
            m_fresh.clear(); m_all.clear(); m_targets.clear(); m_next = m_look = 0; m_swept = false;
            return before != 0;
        }
        std::erase_if(m_targets, [&](const Target& t) {
            const bool gone = !engine.exists(t.object) || (t.place == Place::menu && !menus) || !still(engine, t);
            changed |= gone;
            return gone;
        });
        for (auto& t : m_targets) {
            // A text can be seen before the game has put it into its view.
            if (t.by_name && t.place == Place::menu && engine.in_hud_view(t.object)) { t.place = Place::hud; changed = true; }
            if (t.place == Place::hud) learn(id_in(engine.text(t.object)));
        }

        std::erase_if(m_fresh, [&](const Fresh& f) { return now > f.until; });
        for (size_t left = (std::min)(step, m_fresh.size()); left > 0; --left) {
            m_look = m_look < m_fresh.size() ? m_look : 0;
            auto* object = m_fresh[m_look++].object;
            if (engine.exists(object)) changed |= add(engine, object, menus);
        }
        for (auto* object : fresh) {
            if (engine.exists(object)) changed |= add(engine, object, menus);
            m_fresh.push_back({object, now + watch_ms});
        }

        if (m_all.empty() && (!m_swept || now - m_swept_ms >= sweep_every_ms)) {
            m_all = engine.all();
            m_next = 0; m_swept = true; m_swept_ms = now;
        }
        const auto end = (std::min)(m_all.size(), m_next + step);
        for (; m_next < end; ++m_next)
            if (engine.exists(m_all[m_next])) changed |= add(engine, m_all[m_next], menus);
        if (m_next >= m_all.size()) { m_all.clear(); m_next = 0; }
        return changed;
    }
    const std::vector<Target>& targets() const { return m_targets; }

private:
    struct Fresh { void* object; uint64_t until; };

    void learn(std::wstring_view id) { if (!id.empty()) m_id = id; }
    bool still(Engine& engine, const Target& t) const {
        return t.by_name ? is_named(engine, t.object) : has_own_id(engine.text(t.object));
    }
    static bool is_named(Engine& engine, void* object) {
        const auto name = engine.name(object);
        return named(name, L"uid") || named(name, L"txtuid");
    }
    // The whole number, not a longer one that happens to contain it.
    bool has_own_id(std::wstring_view text) const {
        const auto digit = [&](size_t i) { return i < text.size() && text[i] >= L'0' && text[i] <= L'9'; };
        for (size_t at = 0; !m_id.empty() && (at = text.find(m_id, at)) != std::wstring_view::npos; ++at)
            if (!digit(at - 1) && !digit(at + m_id.size())) return true;
        return false;
    }
    bool add(Engine& engine, void* object, bool menus) {
        if (m_targets.size() >= most_targets || std::ranges::any_of(m_targets, [&](const Target& t) { return t.object == object; })) return false;
        Target t{object};
        if (is_named(engine, object)) {
            t.by_name = true;
            t.place = engine.in_hud_view(object) ? Place::hud : Place::menu;
            if (t.place == Place::hud) learn(id_in(engine.text(object)));
        } else if (has_own_id(engine.text(object))) t.place = Place::menu;
        if (t.place == Place::none || (t.place == Place::menu && !menus)) return false;
        m_targets.push_back(t);
        return true;
    }

    std::wstring m_id;
    std::vector<Target> m_targets;
    std::vector<Fresh> m_fresh;
    std::vector<void*> m_all;
    size_t m_next{}, m_look{};
    uint64_t m_swept_ms{};
    bool m_swept{};
};

// The script says "1" while the HUD's ID is found and every found text stayed hidden, "0" otherwise. Without a "1" for
// five seconds the hide is not confirmed, and a recording gets a note instead of the boxes it once had.
class Confirmed {
public:
    void report(bool hidden, uint64_t now) { if (hidden) m_at.store(now, std::memory_order_relaxed); }
    bool recent(uint64_t now) const {
        const auto at = m_at.load(std::memory_order_relaxed);
        return at != 0 && (now < at || now - at < 5000);
    }
private:
    std::atomic<uint64_t> m_at{0};
};
}
