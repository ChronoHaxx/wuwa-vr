#include "WuWaVrMenuHost.hpp"

// Before windows.h (via Framework.hpp), whose min / max macros break std::min in it.
#include "utility/WuWaMonoNativeProjection.hpp"
#include "utility/WuWaLguiViewport.hpp"

#include <imgui_internal.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <spdlog/spdlog.h>

#include "Framework.hpp"
#include "Mod.hpp"
#include "Mods.hpp"
#include "mods/VR.hpp"
#include "utility/WuWaClvRefresh.hpp"
#include "utility/WuWaDofSync.hpp"
#include "utility/WuWaNearClip.hpp"
#include "utility/WuWaGodRay.hpp"
#include "utility/WuWaReflectionCapture.hpp"
#include "utility/WuWaStatusText.hpp"
#include "utility/WuWaConfigSave.hpp"
#include "utility/WuWaLocalization.hpp"
#include "utility/WuWaLocalizedUI.hpp"
#include "utility/WuWaRunMarker.hpp"
#include "utility/WuWaStepPlan.hpp"
#include "utility/WuWaInputActivity.hpp"
#include "utility/WuWaVrMenu.hpp"
#include "utility/WuWaShortcutKeys.hpp"
#include "utility/WuWaPad3D.hpp"

namespace wuwa_menu_host {
namespace {
using namespace wuwa_menu;

bool classic{};
std::atomic<int> open_request{};
State state{};
MoveReader mover{};
StickReader stick{};
wuwa_steps::Runner steps{};
std::vector<Page> pages{};
std::string built_key{};
bool built_with_test{};
std::atomic<std::uint64_t> showing_until{};

// VR setup (1.2.7): shown in the menu's place while it runs. Opened once on the first VR launch (from the
// welcome screen) or from the Menu page (straight to the questions). WuWaSetup_Version counts as answered
// at this number; raise it when a release adds a question every player should see.
constexpr int32_t setup_version = 1;
Setup setup{};
bool setup_active{}, setup_auto{};

// Recorder state, read once per frame; the clock starts when recording does.
std::string rec_state{"offline"};
double rec_since{-1.0};

// VR controller buttons read straight from the runtime, as presses.
struct PadEdges { bool accept{}, back{}, prev_page{}, next_page{}; } pad_was{};
// Move menu (test 3j): placing the menu around you with any input.
std::atomic<bool> moving_menu{false};
PadEdges move_was{};
double move_last{};
bool swallow_click{};

// Problem reports from the Record page.
int report_kind{};
std::string report_status{};

std::mutex hint_mutex{};
CinemaHint hint{};
// Test 16: "someone at your eyes" uses the same once-per-episode timing; an episode
// ends after two minutes without such a character.
CinemaHint near_hint{300, 5000, 120000};
constexpr int32_t near_note_count = 3;
// Test 19: the story camera nudge's buttons, a second and a half into a story scene in full VR; a scene
// ends after two minutes without story shots (owner, 17 Oct: so new players know they can move).
CinemaHint story_hint{1500, 6000, 120000};
constexpr int32_t story_note_count = 3;
int hint_kind{}; // 1 cinematic scene, 2 someone at your eyes, 3 the story camera nudge, 4 recording stopped, 6 the player ID may show
// A recording that ends without the menu's stop (the drive nearly full, a stalled recorder, the WuWa VR app
// closing) is noted in the headset for 8 s: on 19 Oct 2026 a session ended unseen and the footage after it
// was never recorded. rec_note: 1 saved, 2 error, 3 the app closed.
int rec_note{};
std::uint64_t rec_note_until{};
// Until 4.0.0 a black box covered the player ID when the hide was not confirmed; now a recording gets this note, once.
std::uint64_t id_note_until{};

std::int64_t unix_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

double seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string local_time() {
    const auto now = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &now);
    char text[16]{};
    std::strftime(text, sizeof(text), "%H:%M:%S", &local);
    return text;
}

// Settings are found once by config key; UEVR's mods live for the whole process.
IModValue* find(std::string_view key) {
    for (auto& mod : g_framework->get_mods()->get_mods()) {
        if (auto* value = mod->get_value(key)) return value;
    }
    return nullptr;
}

IModValue* cached(const char* key) {
    static std::vector<std::pair<std::string, IModValue*>> cache;
    for (const auto& [name, value] : cache) {
        if (name == key) return value;
    }
    auto* value = find(key);
    if (value) cache.emplace_back(key, value);
    return value;
}

template <typename T>
ModValue<T>* typed(const char* key) {
    static std::vector<std::pair<std::string, ModValue<T>*>> cache;
    for (const auto& [name, value] : cache) {
        if (name == key) return value;
    }
    auto* value = dynamic_cast<ModValue<T>*>(find(key));
    if (value) cache.emplace_back(key, value);
    return value;
}

// The OpenXR runtime keeps its own options, outside the mods' settings that
// find() searches, so this setting is reached through the runtime.
ModSlider* resolution_scale() {
    auto* openxr = VR::get()->get_openxr_runtime();
    return openxr && openxr->loaded ? openxr->resolution_scale.get() : nullptr;
}

int camera_mode() {
    auto* mode = typed<int32_t>("WuWaControls_CameraMode");
    return mode ? mode->value() : 0;
}

// Freecam flying style: 0 Polar fly, 1 hover drone, 2 plane, 3 acro drone. Each has its own settings.
int free_style() {
    auto* style = typed<int32_t>("WuWaControls_FreeStyle");
    return style ? style->value() : 0;
}

// Test plans switch settings by config key, exactly like the plugin API
// (including the diorama, which is a request rather than a saved setting).
wuwa_steps::Settings settings_access() {
    wuwa_steps::Settings access;
    access.get = [](const std::string& key) -> std::optional<std::string> {
        if (key == "WuWaDiorama_Enabled") return VR::get()->is_diorama_enabled() ? "true" : "false";
        if (auto* value = find(key)) return value->get();
        return std::nullopt;
    };
    access.set = [](const std::string& key, const std::string& value) {
        if (key == "WuWaDiorama_Enabled") {
            if (VR::get()->physical_gamepad_passthrough()) return false;
            VR::get()->set_diorama_enabled(value == "true");
            return true;
        }
        auto* setting = find(key);
        if (!setting) {
            spdlog::warn("[WuWaSteps] {} is not a setting; left alone", key);
            return false;
        }
        wuwa_auto_save::temporary().write(key, [&] { setting->set(value); });
        spdlog::info("[WuWaSteps] {} = {} (reads back {})", key, value, setting->get());
        return true;
    };
    access.set_for_a_while = [set = access.set](const std::string& key, const std::string& value, const std::string& own) {
        auto* setting = find(key);
        if (!setting) return set(key, value);
        wuwa_auto_save::temporary().hold(key, [&] { return setting->get(); }, [&] { setting->set(value); }, own);
        spdlog::info("[WuWaSteps] {} = {} for this step (reads back {}; {} stays saved)", key, value, setting->get(), own);
        return true;
    };
    return access;
}

bool recording() { return rec_state == "starting" || rec_state == "recording"; }

std::string rec_clock() { return rec_since < 0.0 ? std::string{} : clock_text(seconds() - rec_since); }

void update_recording() {
    rec_state = VR::get()->get_wuwa_controls().menu_recording_state();
    if (rec_state == "recording") {
        if (rec_since < 0.0) rec_since = seconds();
    } else {
        rec_since = -1.0;
    }
}

// Saved with every answer, mark and report, so results say what was actually on.
nlohmann::json context() {
    auto* vr = VR::get().get();
    nlohmann::json settings = nlohmann::json::object();
    for (const char* key : {"VR_RenderingMethod", "VR_NativeStereoFix", "VR_ExtremeCompatibilityMode", "VR_2DScreenMode",
             "VR_MonoTheatreMode", "VR_HorizontalProjectionOverride", "VR_AutoCinema", "VR_DecoupledPitch",
             "WuWaControls_CameraMode", "UI_Size", "UI_Distance", "UI_WuWaHudShape", "WuWaControls_LensMatch",
             "WuWaControls_LensNearest", "WuWaControls_CloseUpNearClip", "WuWaControls_HideNearCharacters", "VR_WuWaDioramaScale",
             "VR_WuWaDioramaForwardOffset", "VR_WuWaDioramaRightOffset", "VR_WuWaDioramaUpOffset", "VR_WuWaUiWindowSize", "VR_WuWaUiStoryWindowSize",
             "WuWaStereo_DepthOfField", "WuWaPrivacy_Mode", "WuWaControls_StoryNudge", "WuWaControls_StoryNudgeKeep",
             "WuWaControls_PitchInScenes", "WuWaControls_DioramaSkillPause"}) {
        if (auto* value = cached(key)) settings[key] = value->get();
    }
    if (auto* scale = resolution_scale()) settings["OpenXR_ResolutionScale"] = scale->get();
    for (const auto& [key, original] : steps.touched()) {
        if (auto* value = find(key)) settings[key] = value->get();
    }
    nlohmann::json result{{"recording", rec_state}, {"diorama", vr->is_diorama_enabled()},
        {"vr_controllers", vr->sightseeing_on()}, {"screen", vr->is_using_2d_screen()}, {"mono", vr->is_using_mono_theatre()},
        {"settings", settings}};
    if (rec_since >= 0.0) result["video_seconds"] = static_cast<int>(seconds() - rec_since);
    return result;
}

std::string recorder_line() {
    if (rec_state == "offline") return N_("Recorder: open the WuWa VR app (launcher) to record.");
    if (rec_state == "unavailable") return N_("Recorder: missing from this launcher package.");
    if (rec_state == "waiting") return N_("Recorder: waiting for the launcher...");
    if (rec_state == "starting") return N_("Recorder: starting.");
    if (rec_state == "recording") return N_("Recorder: recording. Reports and marks note the time in the video.");
    if (rec_state == "finishing") return N_("Recorder: saving the video.");
    if (rec_state == "saved") return N_("Recorder: saved. Open recordings from the launcher.");
    if (rec_state == "error") return N_("Recorder: failed. See WuWa Controls > Recording in the classic menu.");
    return N_("Recorder: ready.");
}

// ---- Rows bound to settings ----

using wuwa_pad3d::Shortcut;
namespace keys = wuwa_pad3d;
namespace btn = wuwa_pad3d::button;

Shortcut pad_and_key(keys::Beats pad, keys::Beats keyboard) {
    Shortcut shortcut;
    shortcut.pad = std::move(pad);
    shortcut.keyboard = std::move(keyboard);
    return shortcut;
}
// The buttons and keys below are the shipped ones; what shows is where the shortcut is now (4.0.2, WuWaShortcutKeys.hpp).
constexpr std::uint32_t shortcut_buttons[]{btn::A, btn::B, btn::LB, btn::RB, btn::LT, btn::RT, btn::View, btn::Menu, btn::Down};
std::uint32_t button_now(std::uint32_t shipped) {
    const auto at = std::find(std::begin(shortcut_buttons), std::end(shortcut_buttons), shipped);
    return at == std::end(shortcut_buttons) ? shipped :
        shortcut_buttons[wuwa_shortcut_keys::button_now(wuwa_shortcut_keys::in_use(), static_cast<int>(at - std::begin(shortcut_buttons)))];
}
keys::Beats vr_key_and(char shipped) { return keys::vr_key_then(std::string(1, wuwa_shortcut_keys::key_now(wuwa_shortcut_keys::in_use(), shipped))); }
// Hold L3, then press; hold the VR key, then press (the controls cards' pairs).
Shortcut l3_and_key(std::uint32_t control, const char* key) { return pad_and_key(keys::l3_then(button_now(control)), vr_key_and(key[0])); }
void add_keys(Item& item, Shortcut shortcut, std::string label = {}) { item.shortcuts.push_back({std::move(label), std::move(shortcut)}); }

// A live status for the help strip: catalog English (N_) or text filled by wuwa_ui::format.
std::function<std::string()> status_of(std::function<std::string()> text) {
    return [text = std::move(text)] { return wuwa_l10n::text(text()); };
}


// What the package ships, or else the code's default (WuWaShippedDefaults.hpp).
template <typename T>
T default_of(const char* key, ModValue<T>& setting) {
    return wuwa_shipped::value<T>(VR::get()->get_wuwa_controls().shipped_settings(), key, setting.default_value());
}

Item setting_toggle(const char* label, const char* help, const char* key) {
    auto item = make(Kind::Toggle, label, help);
    item.key = key;
    item.enabled = [key] { return typed<bool>(key) != nullptr; };
    item.get_bool = [key] { auto* v = typed<bool>(key); return v && v->value(); };
    item.set_bool = [key](bool on) { if (auto* v = typed<bool>(key)) v->value() = on; };
    item.default_text = [key] { auto* v = typed<bool>(key); return std::string{v && default_of(key, *v) ? "On" : "Off"}; };
    item.is_default = [key] { auto* v = typed<bool>(key); return !v || v->value() == default_of(key, *v); };
    item.reset = [key] { if (auto* v = typed<bool>(key)) v->value() = default_of(key, *v); };
    return item;
}

// Default line and reset for number rows: the default in the row's own format.
template <typename T>
void number_default(Item& item, const char* key, const char* format, float step, float shown = 1.0f) {
    item.default_text = [key, format, shown] {
        auto* v = typed<T>(key);
        char text[64]{};
        // The unit translated with its format, as on the row itself (logical text).
        if (v) std::snprintf(text, sizeof(text), wuwa_l10n::translate(format).c_str(),
            static_cast<float>(default_of(key, *v)) * shown);
        return std::string{text};
    };
    item.is_default = [key, step] {
        auto* v = typed<T>(key);
        return !v || std::fabs(static_cast<float>(v->value()) - static_cast<float>(default_of(key, *v))) < step * 0.5f;
    };
    item.reset = [key] { if (auto* v = typed<T>(key)) v->value() = default_of(key, *v); };
}

// shown: what the row shows is the value times this, for settings kept in centimetres and shown in metres.
Item setting_slider(const char* label, const char* help, const char* key, float min, float max, float step, const char* format,
    float shown = 1.0f) {
    auto item = make(Kind::Slider, label, help);
    item.key = key;
    item.enabled = [key] { return typed<float>(key) != nullptr; };
    item.get_float = [key, min] { auto* v = typed<float>(key); return v ? v->value() : min; };
    item.set_float = [key](float value) { if (auto* v = typed<float>(key)) v->value() = value; };
    item.min = min; item.max = max; item.step = step; item.format = format; item.shown = shown;
    number_default<float>(item, key, format, step, shown);
    return item;
}

Item setting_int_slider(const char* label, const char* help, const char* key, int min, int max, int step, const char* format) {
    auto item = make(Kind::Slider, label, help);
    item.key = key;
    item.enabled = [key] { return typed<int32_t>(key) != nullptr; };
    item.get_float = [key, min] { auto* v = typed<int32_t>(key); return static_cast<float>(v ? v->value() : min); };
    item.set_float = [key](float value) { if (auto* v = typed<int32_t>(key)) v->value() = static_cast<int32_t>(std::lround(value)); };
    item.min = static_cast<float>(min); item.max = static_cast<float>(max); item.step = static_cast<float>(step); item.format = format;
    number_default<int32_t>(item, key, format, static_cast<float>(step));
    return item;
}

// Choices are the menu's own short labels for the setting's options, in order.
Item setting_choice(const char* label, const char* help, const char* key, std::vector<std::string> choices) {
    auto item = make(Kind::Choice, label, help);
    item.key = key;
    item.enabled = [key] { return typed<int32_t>(key) != nullptr; };
    item.get_int = [key] { auto* v = typed<int32_t>(key); return v ? static_cast<int>(v->value()) : 0; };
    item.set_int = [key](int value) { if (auto* v = typed<int32_t>(key)) v->value() = value; };
    item.choices = std::move(choices);
    item.default_text = [key, names = item.choices] {
        auto* v = typed<int32_t>(key);
        const int index = v ? static_cast<int>(default_of(key, *v)) : 0;
        return index >= 0 && index < static_cast<int>(names.size()) ? names[index] : std::string{};
    };
    item.is_default = [key] { auto* v = typed<int32_t>(key); return !v || v->value() == default_of(key, *v); };
    item.reset = [key] { if (auto* v = typed<int32_t>(key)) v->value() = default_of(key, *v); };
    return item;
}

Item action(std::string label, std::string help, std::function<void()> run) {
    auto item = make(Kind::Action, std::move(label), std::move(help));
    item.run = std::move(run);
    return item;
}

Item paragraph(std::string text, bool emphasis = false) {
    auto item = make(Kind::Text, std::move(text));
    item.wrap = !emphasis;
    item.emphasis = emphasis;
    return item;
}

// A small heading above rows that belong together (under More settings).
Item section(const char* english) {
    auto item = make(Kind::Text, english);
    item.section = true;
    return item;
}

// A wrapped line whose text is live; it takes no space while empty.
Item live_text(std::function<std::string()> text) {
    auto item = make(Kind::Text, "");
    item.wrap = true;
    // Rows return catalog English (N_) or text already filled by wuwa_ui::format.
    item.value_text = [text = std::move(text)] { return wuwa_l10n::text(text()); };
    return item;
}

// ---- Where the menu floats (full VR and the screen views each keep their own) ----

bool screen_view() {
    auto* vr = VR::get().get();
    return vr->is_using_2d_screen() || vr->is_using_mono_theatre();
}
const char* menu_yaw_key() { return screen_view() ? "UI_WuWaMenuYawScreen" : "UI_WuWaMenuYaw"; }
const char* menu_pitch_key() { return screen_view() ? "UI_WuWaMenuPitchScreen" : "UI_WuWaMenuPitch"; }
// On a screen view "Low" is worked out from the picture each frame (the overlay
// writes it into the screen keys); moving the menu by hand keeps it where it is.
bool screen_low() {
    auto* low = typed<bool>("UI_WuWaMenuScreenLow");
    return screen_view() && low && low->value();
}
void leave_screen_low() {
    if (!screen_view()) return;
    if (auto* low = typed<bool>("UI_WuWaMenuScreenLow")) low->value() = false;
}

void start_moving_menu() {
    leave_screen_low();
    move_was = {true, true, true, true};
    move_last = 0.0;
    moving_menu.store(true, std::memory_order_relaxed);
}

Item menu_angle_slider(const char* label, const char* help, bool vertical) {
    auto item = make(Kind::Slider, label, help);
    const auto key = [vertical] { return vertical ? menu_pitch_key() : menu_yaw_key(); };
    item.enabled = [key] { return typed<float>(key()) != nullptr; };
    item.get_float = [key] { auto* v = typed<float>(key()); return v ? v->value() : 0.0f; };
    item.set_float = [key](float value) { leave_screen_low(); if (auto* v = typed<float>(key())) v->value() = value; };
    item.min = vertical ? -60.0f : -150.0f; item.max = vertical ? 60.0f : 150.0f; item.step = 2.0f; item.format = "%.0f\xC2\xB0";
    return item;
}

// Front, low, left or right of you; "Custom" after moving it anywhere else.
Item menu_place_choice() {
    struct Spot { float yaw, pitch; };
    static constexpr Spot spots[] = {{0.0f, 0.0f}, {0.0f, -28.0f}, {-40.0f, 0.0f}, {40.0f, 0.0f}};
    auto item = make(Kind::Choice, "Menu place",
        "Where this menu floats around you. Full VR and the screen views each keep their own place; on a screen view "
        "Low sits just under the picture, whatever its size and distance, and the menu always stays in front of it.");
    item.enabled = [] { return typed<float>(menu_yaw_key()) != nullptr; };
    item.get_int = [] {
        auto* yaw = typed<float>(menu_yaw_key());
        auto* pitch = typed<float>(menu_pitch_key());
        if (!yaw || !pitch) return 0;
        if (screen_low()) return 1;
        for (int i = 0; i < 4; ++i) {
            if (std::abs(yaw->value() - spots[i].yaw) < 1.0f && std::abs(pitch->value() - spots[i].pitch) < 1.0f) return i;
        }
        return 4;
    };
    item.set_int = [](int value) {
        auto* yaw = typed<float>(menu_yaw_key());
        auto* pitch = typed<float>(menu_pitch_key());
        if (!yaw || !pitch || value < 0 || value > 3) return;
        if (screen_view()) {
            if (auto* low = typed<bool>("UI_WuWaMenuScreenLow")) {
                low->value() = value == 1;
                if (value == 1) return;
            }
        }
        yaw->value() = spots[value].yaw;
        pitch->value() = spots[value].pitch;
    };
    item.choices = {"Front", "Low", "Left", "Right", "Custom"};
    // The default place of this kind of view: its two angles, and on a screen view Low.
    item.default_text = [] { return std::string{screen_view() ? "Low" : "Front"}; };
    item.is_default = [] {
        if (screen_view()) return screen_low();
        for (const char* key : {menu_yaw_key(), menu_pitch_key()}) {
            auto* angle = typed<float>(key);
            if (angle && std::abs(angle->value() - default_of(key, *angle)) >= 1.0f) return false;
        }
        return true;
    };
    item.keep = []() -> std::function<void()> { // also a place that is none of the four
        const char* yaw = menu_yaw_key();
        const char* pitch = menu_pitch_key();
        auto* low = typed<bool>("UI_WuWaMenuScreenLow");
        auto* now_yaw = typed<float>(yaw);
        auto* now_pitch = typed<float>(pitch);
        if (!now_yaw || !now_pitch) return {};
        return [yaw, pitch, low, was_low = low && low->value(), was_yaw = now_yaw->value(), was_pitch = now_pitch->value()] {
            if (low) low->value() = was_low;
            if (auto* angle = typed<float>(yaw)) angle->value() = was_yaw;
            if (auto* angle = typed<float>(pitch)) angle->value() = was_pitch;
        };
    };
    item.reset = [] {
        if (screen_view()) if (auto* low = typed<bool>("UI_WuWaMenuScreenLow")) low->value() = true;
        for (const char* key : {menu_yaw_key(), menu_pitch_key()}) if (auto* angle = typed<float>(key)) angle->value() = default_of(key, *angle);
    };
    return item;
}

// Close-up match lives in the camera script; the status is its live report.
Item lens_slider() {
    return setting_slider("Close-up match",
        "Dialogue shots use a zoom lens your headset's wide view can't show, so people look small and far. This moves you nearer, "
        "per shot, so they keep this share of their 2D size. At 0 you stay at the game camera's own spot, 100 matches the "
        "2D shot and above 100 comes closer still. Game camera in full VR only.",
        "WuWaControls_LensMatch", 0.0f, 150.0f, 5.0f, "%.0f%%");
}

Item lens_nearest_slider() {
    return setting_slider("Closest distance",
        "How near Close-up match may bring you to the person in the shot. Lower comes closer. Close-up match at 100 "
        "already gives the 2D size; this only stops it short when the shot is very tight.", "WuWaControls_LensNearest", 5.0f, 150.0f, 5.0f, "%.0f cm");
}

// Story camera nudge (02_WuWaVR_PolarControls.lua).
Item story_nudge_toggle() {
    return setting_toggle("Story camera nudge",
        "In story and dialogue shots, moves the camera nearer or farther along its own view, and keeps following the "
        "shot's camera moves. L3 + Y + X goes back to the game's spot. Keyboard: Page Up, Page Down and Home. Game "
        "camera in full VR only.",
        "WuWaControls_StoryNudge");
}

Item story_nudge_keep_choice() {
    auto item = setting_choice("Keep the nudge",
        "Until the next cut: each shot starts at the game's spot again. For the whole scene: your nudge stays until "
        "the story shots end.",
        "WuWaControls_StoryNudgeKeep", {"Until the next cut", "For the whole scene"});
    item.enabled = [] { auto* on = typed<bool>("WuWaControls_StoryNudge"); return on && on->value(); };
    return item;
}

// The nudge the camera script applies now is at least a centimetre either way.
bool story_nudged() {
    const auto now = VR::get()->get_wuwa_controls().story_nudge_now();
    return !now.empty() && std::abs(std::atof(now.c_str())) >= 1.0;
}

Item story_nudge_reset() {
    auto item = action("Reset story camera nudge",
        "Puts the camera back at the game's spot now, as L3 + Y + X does. Only while a nudge is in use.",
        [] { VR::get()->get_wuwa_controls().reset_story_nudge(); });
    item.enabled = story_nudged;
    return item;
}

Item story_hint_toggle() {
    auto item = setting_toggle("Note about the story camera nudge",
        "A short note with the buttons in your first story scenes. It turns itself off after 3 notes, or once you "
        "have used the nudge.",
        "WuWaControls_StoryNudgeHint");
    item.enabled = [] { auto* on = typed<bool>("WuWaControls_StoryNudge"); return on && on->value(); };
    return item;
}

Item lens_subject_choice() {
    return setting_choice("Close-up aims at",
        "Characters in the shot: the person the game focuses on (or nearest the middle of the 2D frame), and Close-up match "
        "stops behind anyone in front of them, as in over-the-shoulder shots. Game focus only: aims by the game's focus "
        "distance alone and does not look for people.",
        "WuWaControls_LensSubject", {"Characters in the shot", "Game focus only"});
}

Item lens_follow_choice() {
    return setting_choice("Within a shot",
        "Track the camera: the distance is measured at each cut, then follows only the game camera's own moves, so a focus "
        "change cannot move you. Fixed per shot: the distance stays as it was at the cut. Follow the focus: it also moves "
        "when the game changes focus.",
        "WuWaControls_LensFollow", {"Track the camera", "Fixed per shot", "Follow the focus"});
}

Item near_hide_toggle() {
    return setting_toggle("Hide characters at your eyes",
        "In story close-ups, a character right at your eyes but outside the flat shot (VR shows more around it) is hidden "
        "whole while it is there. Anyone the flat shot shows stays.",
        "WuWaControls_HideNearCharacters");
}

Item near_hint_toggle() {
    return setting_toggle("Note when someone is at your eyes",
        "While hiding is off: a short note with the shortcut, once per scene, when a character is right at your eyes. "
        "After 3 notes it turns itself off.",
        "WuWaControls_NearHint");
}

Item near_clip_slider() {
    return setting_slider("Near clip in close-ups",
        "In story close-ups nothing nearer than this is drawn. It slices characters and props open, so it is off by default "
        "(10 cm, the game's own value); Hide characters at your eyes is the cleaner fix. Game camera in full VR only.",
        "WuWaControls_CloseUpNearClip", 10.0f, 50.0f, 5.0f, "%.0f cm");
}

// The OpenXR render resolution, in a few steps. Each change rebuilds the eye
// images (as a view switch does), so it is a choice rather than a held slider.
Item resolution_choice() {
    static const float scales[]{0.6f, 0.7f, 0.8f, 0.9f, 1.0f, 1.1f, 1.2f};
    auto item = make(Kind::Choice, "Render resolution",
        "Pixels per eye compared with what your headset asks for. Lower is smoother in full VR. It changes after a moment.");
    item.key = "OpenXR_ResolutionScale";
    item.enabled = [] { return resolution_scale() != nullptr; };
    item.get_int = [] {
        auto* v = resolution_scale();
        const float now = v ? v->value() : 1.0f;
        int best = 4;
        for (int i = 0; i < 7; ++i) {
            if (std::fabs(scales[i] - now) < std::fabs(scales[best] - now)) best = i;
        }
        return best;
    };
    item.set_int = [](int value) {
        if (auto* v = resolution_scale()) v->value() = scales[std::clamp(value, 0, 6)];
    };
    item.choices = {"60%", "70%", "80%", "90%", "100%", "110%", "120%"};
    const auto standard = [] {
        auto* v = resolution_scale();
        return v ? default_of<float>("OpenXR_ResolutionScale", *v) : 1.0f;
    };
    item.default_text = [standard] {
        char text[16]{};
        std::snprintf(text, sizeof(text), "%.0f%%", standard() * 100.0f);
        return std::string{text};
    };
    item.is_default = [standard] { auto* v = resolution_scale(); return !v || std::fabs(v->value() - standard()) < 0.005f; };
    item.reset = [standard] { if (auto* v = resolution_scale()) v->value() = standard(); };
    return item;
}

// The WuWa VR menu, cards and notices; each language is listed in its own script.
Item language_choice() {
    const auto options = wuwa_l10n::languages();
    auto item = make(Kind::Choice, "Language",
        "For the WuWa VR menu, the controls cards and notices. The game's own language is set in the game.");
    item.get_int = [options] {
        const auto now = wuwa_l10n::requested_language();
        for (size_t i = 0; i < options.size(); ++i) {
            if (options[i].id == now) return static_cast<int>(i);
        }
        return 0;
    };
    item.set_int = [options](int value) {
        const auto& id = options[std::clamp(value, 0, static_cast<int>(options.size()) - 1)].id;
        if (auto* v = typed<std::string>("WuWaLocale")) v->value() = id;
        wuwa_l10n::request(id, Framework::get_persistent_dir("wuwa-languages"));
    };
    for (const auto& option : options) item.choices.push_back(wuwa_l10n::native_name(option.id));
    return item;
}

Item view_choice() {
    auto item = make(Kind::Choice, "View mode",
        "Full VR: the game all around you. Stereo screen: a big 3D screen, for menus and scenes that look wrong in full VR. "
        "Mono theatre: a flat screen, the same picture in both eyes.");
    item.get_int = [] {
        auto* vr = VR::get().get();
        return vr->is_using_mono_theatre() ? 2 : vr->is_using_2d_screen() ? 1 : 0;
    };
    item.set_int = [](int value) {
        auto* vr = VR::get().get();
        if (value == 2) {
            vr->set_mono_theatre_manually(true);
        } else {
            vr->set_mono_theatre_manually(false);
            vr->set_stereo_screen_manually(value == 1);
        }
    };
    item.choices = {"Full VR", "Stereo screen", "Mono theatre"};
    add_keys(item, pad_and_key(keys::triggers_then(keys::press(btn::R3)), vr_key_and('1')), N_("Full VR / stereo screen"));
    add_keys(item, pad_and_key(keys::triggers_then(keys::long_press(btn::R3, 0.8f)), vr_key_and('2')), N_("Mono theatre"));
    return item;
}

Item camera_choice() {
    auto item = setting_choice("Camera",
        "Game camera: WuWa's own camera. Fixed third person: a steady camera behind you. Freecam: fly the camera anywhere, "
        "for cutscenes and photos. First person: through your character's eyes. Options for each are on the Camera page.",
        "WuWaControls_CameraMode", {"Game camera", "Fixed third person", "Freecam", "First person"});
    add_keys(item, l3_and_key(btn::View, "F"), N_("First person"));
    add_keys(item, l3_and_key(btn::RB, "T"), N_("Fixed third person"));
    add_keys(item, pad_and_key({keys::press(btn::R3, 2)}, vr_key_and('C')), N_("Freecam"));
    return item;
}

Item record_toggle() {
    auto record = make(Kind::Toggle, "Record video",
        "Records the headset view through the WuWa VR app, which must be open. Your player ID stays hidden "
        "(Hide player IDs, on the Record page).");
    record.enabled = [] {
        return rec_state != "offline" && rec_state != "unavailable" && rec_state != "waiting" && rec_state != "finishing" &&
            rec_state != "busy";
    };
    record.session_only = true;
    record.get_bool = [] { return recording(); };
    record.set_bool = [](bool on) {
        if (on != recording()) VR::get()->get_wuwa_controls().menu_recording_toggle();
    };
    record.value_text = [] {
        if (rec_state == "recording") return "REC " + rec_clock();
        if (rec_state == "starting") return wuwa_l10n::text(N_("Starting"));
        if (rec_state == "finishing") return wuwa_l10n::text(N_("Saving"));
        return std::string{};
    };
    record.status = [] { return wuwa_l10n::text(recorder_line()); };
    return record;
}

void save_report(const std::string& problem) {
    try {
        const auto folder = Framework::get_persistent_dir() / "wuwa-reports";
        std::error_code ec;
        std::filesystem::create_directories(folder, ec);
        nlohmann::json line{{"event", "report"}, {"unix_ms", unix_ms()}, {"problem", problem}, {"context", context()}};
        if (const auto* step = steps.step()) {
            line["plan"] = steps.plan()->id;
            line["step"] = step->id;
        }
        std::ofstream out{folder / "reports.jsonl", std::ios::binary | std::ios::app};
        out << line.dump() << '\n';
        if (!out) throw std::runtime_error("could not write");
        report_status = "Saved at " + local_time() + (rec_since >= 0.0 ? ", " + rec_clock() + " into the video" : std::string{}) +
            ". Folder: UEVR profile > wuwa-reports.";
    } catch (const std::exception& e) {
        report_status = wuwa_ui::format("Not saved: %s", e.what());
    }
}

// ---- VR setup ----

// The questions read and write the same settings as the pages. Recommended marks the shipped default, except
// the blur (Lelouche, 4 Nov 2026: depth of field is better off in VR; owner, 5 Nov: ask in a first-launch setup
// rather than change the default). Camera tilt recommends neither: it is a matter of taste and stomach.
std::vector<SetupQuestion> setup_questions() {
    std::vector<SetupQuestion> questions;
    {
        SetupQuestion question{N_("Camera"), N_("How you see the world. You can change it any time on the Home page.")};
        question.choices = {
            {N_("Game camera"), N_("WuWa's own camera, all around you in 3D. Best for most play."), true},
            {N_("First person"), N_("Through your character's eyes.")},
            {N_("Fixed third person"), N_("A steady camera behind your character that does not swing around.")}};
        question.get = [] {
            const int mode = camera_mode();
            return mode == 0 ? 0 : mode == 3 ? 1 : mode == 1 ? 2 : -1; // freecam: your own setting
        };
        question.set = [](int choice) {
            if (auto* mode = typed<int32_t>("WuWaControls_CameraMode")) mode->value() = choice == 1 ? 3 : choice == 2 ? 1 : 0;
        };
        questions.push_back(std::move(question));
    }
    {
        SetupQuestion question{N_("Background blur"), N_("The 2D game blurs what lies behind the subject (depth of field). "
            "In VR your eyes do the focusing, so most players find it easier without.")};
        question.choices = {
            {N_("Off"), N_("Everything stays sharp."), true},
            {N_("On"), N_("The 2D game's blur, in both eyes.")}};
        question.get = [] {
            auto* blur = typed<bool>("WuWaStereo_DepthOfField");
            return blur ? (blur->value() ? 1 : 0) : -1;
        };
        question.set = [](int choice) {
            if (auto* blur = typed<bool>("WuWaStereo_DepthOfField")) blur->value() = choice == 1;
        };
        questions.push_back(std::move(question));
    }
    {
        SetupQuestion question{N_("Camera tilt"), N_("When the game camera looks up or down, your view can tilt with it.")};
        question.choices = {
            {N_("Tilt with the game camera"), N_("As in the 2D game. Some players feel it in their stomach.")},
            {N_("Keep the horizon level"), N_("Only your head looks up and down (decoupled pitch). Steadier. Story scenes "
                "and ultimates keep the game's tilt.")}};
        question.get = [] { return VR::get()->is_decoupled_pitch_enabled() ? 1 : 0; };
        question.set = [](int choice) { VR::get()->set_decoupled_pitch(choice == 1); };
        questions.push_back(std::move(question));
    }
    {
        SetupQuestion question{N_("Story scenes"), N_("Story scenes and conversations can stay in full VR or switch to a "
            "screen while they play.")};
        question.choices = {
            {N_("Keep your view"), N_("Stay in full VR, or whichever view you are in."), true},
            {N_("Stereo screen"), N_("A big 3D screen, framed like the 2D game.")},
            {N_("Mono theatre"), N_("A flat screen, the same picture in both eyes.")}};
        question.get = [] {
            auto* automatic = typed<bool>("VR_AutoCinema");
            auto* story = typed<int32_t>("VR_AutoStoryPresentation");
            if (!automatic || !story) return -1;
            return automatic->value() ? std::clamp(story->value(), 0, 2) : 0;
        };
        question.set = [](int choice) {
            if (auto* story = typed<int32_t>("VR_AutoStoryPresentation")) story->value() = choice;
            // A screen needs automatic switching; keeping your view leaves it as it is (story videos and pictures).
            if (choice > 0) {
                if (auto* automatic = typed<bool>("VR_AutoCinema")) automatic->value() = true;
            }
        };
        questions.push_back(std::move(question));
    }
    return questions;
}

void start_setup_run(bool automatic) {
    if (setup.questions.empty()) setup.questions = setup_questions();
    setup.done_detail = automatic ? N_("Back to the game.") : N_("Back to the menu.");
    setup_start(setup, automatic);
    setup_active = true;
    setup_auto = automatic;
    classic = false;
}

// Answered or skipped: saved as done (the config is written when the menu closes) and logged with the answers.
void finish_setup() {
    if (auto* done = typed<int32_t>("WuWaSetup_Version")) done->value() = (std::max)(done->value(), setup_version);
    std::string answers;
    for (const auto& question : setup.questions) {
        const int now = question.get ? question.get() : -1;
        answers += (answers.empty() ? "" : ", ") + question.title + " = " +
            (now >= 0 && now < static_cast<int>(question.choices.size()) ? question.choices[now].label : std::string{"own setting"});
    }
    spdlog::info("[WuWa] VR setup {}{}: {}", setup.result == SetupResult::Done ? "finished" : "skipped",
        setup_auto ? " (first launch)" : "", answers);
    setup_active = false;
    if (setup_auto) state.close_requested = true; // first launch: straight back to the game
}

// ---- Pages ----
// Pictures, Help and fewer pages (owner, 28 Dec 2026): Views took in Graphics, Camera took in Comfort, Interface is HUD.
// 1.2.7 lean menu (owner, 5 Nov 2026: "make our VR menu more lean and better designed"; the proposal of the
// same day): Home tiles for what you switch while playing, then one page per subject, every setting in one
// place. Each page opens with its essentials; the rest sit under More settings, which stays open until the
// menu closes. Notes that were rows of their own join the help (help_more keeps their translations), status
// lines show in the help strip, and rows with a shortcut play it on a 3D controller there.

// More settings: page titles opened since the menu opened.
std::vector<std::string> more_open{};
bool is_open(const std::string& title) { return std::find(more_open.begin(), more_open.end(), title) != more_open.end(); }

// What shows each setting (WuWaMenuPictures.cpp), and the short line above its pictures where the first sentence of its help
// does not say it well. Settings without anything to see (sound, saving, sharing) keep their text.
struct PictureOf { const char* page; const char* label; const char* picture; const char* brief; };
constexpr PictureOf pictures_of[]{
    {"", "View mode", "view", N_("Full VR is all around you. The screens float in front of you.")},
    {"", "Render resolution", "resolution", nullptr},
    {"", "Background blur", "blur", nullptr},
    {"", "Story scenes use", "story", nullptr},
    {"", "Automatic cinematic screen", "cinema", nullptr},
    {"", "Story pictures use", "story-picture", nullptr},
    {"", "Cinematic scene note", "note", nullptr},
    {"", "Match cinematic framing", "eye-framing", nullptr},
    {"", "Screen lens", "lens", nullptr},
    {"", "3D depth", "depth", nullptr},
    {"", "Both eyes get", "eye-effects", nullptr},
    {"", "Blur strength, full VR", "blur-strength", nullptr},
    {"", "Blur strength, screens", "blur-strength", nullptr},
    {"", "Ambient occlusion", "contact", nullptr},
    {"", "Hide cutscene bars in full VR", "bars", nullptr},
    {"", "Full ground detail", "ground", nullptr},
    {"", "Same detail distance as the flat game", "detail", nullptr},
    {"", "Stop objects blinking on walls", "blink", nullptr},
    {"", "Match far detail between eyes", "eye-detail", nullptr},
    {"", "God ray correction", "eye-rays", nullptr},
    {"", "Reflection correction", "eye-mirror", nullptr},
    {"", "Refresh far lighting automatically", "eye-light", nullptr},
    {"", "Refill far lighting now", "eye-light", nullptr},
    {"", "Camera", "camera", N_("The game's own camera, a steady one, one that flies, or your character's eyes.")},
    {"", "Close-up match", "closer", N_("How near you stand when someone talks to you.")},
    {"", "Closest distance", "closest", nullptr},
    {"", "Story camera nudge", "nudge", nullptr},
    {"", "Hide characters at your eyes", "in-the-way", nullptr},
    {"", "Near clip in close-ups", "clip", nullptr},
    {"", "Note when someone is at your eyes", "note", nullptr},
    {"", "Note about the story camera nudge", "note", nullptr},
    {"", "Smooth camera turns", "smooth", nullptr},
    {"", "Smooth camera tilt", "smooth-tilt", nullptr},
    {"", "Smoothing speed", "smooth-speed", nullptr},
    {"", "Keep the horizon level", "level", nullptr},
    {"", "Keep the HUD level too", "level-hud", nullptr},
    {"", "Level the game camera now", "level-once", nullptr},
    {"", "World scale", "world-scale", nullptr},
    {"", "Recenter view", "recenter", nullptr},
    {"", "Recenter", "recenter", nullptr},
    {"Camera", "Distance", "fixed-distance", nullptr},
    {"Camera", "Forward / back", "move-forward", nullptr},
    {"Camera", "Left / right", "move-right", nullptr},
    {"Camera", "Up / down", "move-up", nullptr},
    {"", "Diorama scale", "diorama-scale", nullptr},
    {"", "Diorama", "diorama", nullptr},
    {"", "Portal window", "portal", nullptr},
    {"", "Walk by default", "walk", nullptr},
    {"", "Game UI", "game-ui", nullptr},
    {"", "Show game UI", "game-ui", nullptr},
    {"", "HUD size", "hud-size", nullptr},
    {"", "HUD distance", "hud-distance", nullptr},
    {"", "HUD follows your head", "hud-follow", N_("On, the HUD turns with your head. Off, it stays put and you look at it.")},
    {"HUD", "Up / down", "hud-up", nullptr},
    {"HUD", "Left / right", "hud-right", nullptr},
    {"", "16:9 UI layout", "hud-layout", nullptr},
    {"", "HUD shape (full VR)", "hud-shape", nullptr},
    {"", "Controls cards", "card", nullptr},
    {"", "Keep the controls card open", "card-kept", nullptr},
    {"", "Card size", "card-size", nullptr},
    {"", "Card place", "card-place", nullptr},
    {"", "Card height", "card-height", nullptr},
    {"", "Card distance", "card-distance", nullptr},
    {"", "View hints", "note", nullptr},
    {"", "Hide player IDs", "player-id", nullptr},
    {"", "Video style", "video", N_("What the video shows: both eyes, one steady wide picture, or all that one eye sees.")},
    {"", "Showcase view height", "video-height", nullptr},
    {"", "HUD in the desktop window", "window-hud", nullptr},
    {"", "Steady desktop window", "steady", nullptr},
    {"", "Steadiness", "steady", nullptr},
    {"", "Level horizon", "level-first", nullptr},
    {"", "Reset story camera nudge", "nudge-back", nullptr},
    {"", "Diorama: normal view in ultimates", "diorama-ultimate", nullptr},
    {"", "Game camera tilt in story scenes and ultimates", "tilt-scenes", nullptr},
    {"", "Reset camera offset", "offset-back", nullptr},
    {"", "Diorama: forward / back", "diorama-forward", nullptr},
    {"", "Diorama: left / right", "diorama-right", nullptr},
    {"", "Diorama: up / down", "diorama-up", nullptr},
    {"", "Reset diorama camera", "diorama-back", nullptr},
    {"", "Lean the view", "lean", nullptr},
    {"", "Bank the view", "lean", nullptr},
    {"", "Camera tilt", "drone-tilt", nullptr},
    {"", "Collide with the world", "collide", nullptr},
    {"", "Your body", "body", nullptr},
    {"", "Reset HUD shape", "hud-repair", nullptr},
    {"", "Refresh HUD layout", "hud-repair", nullptr},
};
void add_picture(const std::string& page, Item& item) {
    if (!item.picture.empty()) return;
    for (const auto& one : pictures_of) {
        if (item.label != one.label || (*one.page && page != one.page)) continue;
        item.picture = one.picture;
        if (one.brief) item.brief = one.brief;
        return;
    }
}

// Every row of the pages below, as it was made: the Help pages show some of them again.
struct Row { std::string page; Item item; };
std::vector<Row> rows{};

// Appends a page's rarely used rows behind a More settings row.
void add_more(Page& page, std::vector<Item> more_rows) {
    const std::string title = page.title;
    for (auto& row : page.items) { add_picture(title, row); rows.push_back({title, row}); }
    for (auto& row : more_rows) { add_picture(title, row); rows.push_back({title, row}); }
    if (more_rows.empty()) return;
    int count = 0;
    for (auto& row : more_rows) {
        if (row.kind != Kind::Text) ++count;
        auto earlier = std::move(row.visible);
        row.visible = [title, earlier] { return is_open(title) && (!earlier || earlier()); };
    }
    auto more = make(Kind::Action, N_("More settings"), N_("The rest of this page's settings, for edge cases. They stay open until the menu closes."));
    more.visible = [title] { return !is_open(title); };
    more.run = [title] { if (!is_open(title)) more_open.push_back(title); };
    more.value_text = [count] { return wuwa_l10n::visual(wuwa_ui::format(N_("%d more"), count)); };
    page.items.push_back(std::move(more));
    for (auto& row : more_rows) page.items.push_back(std::move(row));
}

// Automatic first in the list; the saved value keeps fixed slots at 0-3 and Automatic at 4.
Item slot_choice() {
    auto item = make(Kind::Choice, "Controller slot",
        "Which Xbox controller slot the VR controllers share. Automatic uses the one with a controller, such as a "
        "treadmill's virtual pad.");
    item.enabled = [] { return typed<int32_t>("VR_WuWaVRControllerSlot") != nullptr; };
    item.get_int = [] {
        auto* v = typed<int32_t>("VR_WuWaVRControllerSlot");
        const int saved = v ? static_cast<int>(v->value()) : 4;
        return saved >= 0 && saved <= 3 ? saved + 1 : 0;
    };
    item.set_int = [](int value) {
        if (auto* v = typed<int32_t>("VR_WuWaVRControllerSlot")) v->value() = value <= 0 ? 4 : value - 1;
    };
    item.choices = {"Automatic", "Slot 0", "Slot 1", "Slot 2", "Slot 3"};
    number_default<int32_t>(item, "VR_WuWaVRControllerSlot", "%.0f", 1.0f);
    item.default_text = [] { return std::string{"Automatic"}; };
    return item;
}

Item controllers_toggle(VR* vr) {
    auto controllers = make(Kind::Toggle, "VR controllers",
        "Use the VR controllers as an Xbox pad for walking and sightseeing.");
    controllers.get_bool = [vr] { return vr->sightseeing_on(); };
    controllers.set_bool = [vr](bool on) { vr->set_sightseeing_on(on, "VR menu"); };
    controllers.session_only = true;
    controllers.status = status_of([vr] { return vr->sightseeing_status(); });
    Shortcut hold_menu;
    hold_menu.vr = {keys::long_press(btn::Menu, 1.0f)};
    hold_menu.vr_only = true;
    add_keys(controllers, std::move(hold_menu));
    return controllers;
}

// The game's HUD and menus, as L3 + B or the VR key + H (1.2.7: before, only a shortcut or the classic menu).
Item game_ui_toggle() {
    auto item = setting_toggle("Show game UI",
        "The game's HUD and menus. Off hides them all, menus too, for clean pictures and videos.",
        "VR_EnableGUI");
    add_keys(item, l3_and_key(btn::B, "H"));
    return item;
}

Item portal_toggle() {
    auto item = setting_toggle("Portal window",
        "Shows the game through a window in front of you instead of all around you.", "WindowMode_Enabled");
    add_keys(item, l3_and_key(btn::LT, "3"));
    return item;
}

Item diorama_toggle(VR* vr) {
    auto diorama = make(Kind::Toggle, "Diorama (miniature world)",
        "Shows the world as a miniature around you, with the portal on or off. Needs Native Stereo.");
    diorama.enabled = [vr] { return !vr->physical_gamepad_passthrough(); };
    diorama.get_bool = [vr] { return vr->is_diorama_enabled(); };
    diorama.set_bool = [vr](bool on) { vr->set_diorama_enabled(on); };
    diorama.session_only = true;
    add_keys(diorama, l3_and_key(btn::RT, "4"));
    return diorama;
}

// HUD / mouse mode (L3 + LB): the controller drives the mouse and places the HUD. Starts off each launch.
Item mouse_mode_toggle() {
    auto item = make(Kind::Toggle, "HUD / mouse mode",
        "The controller moves the mouse (A clicks, B goes back) and places the HUD (LT / RT distance, LB / RB height); the "
        "game gets no controller input meanwhile. Off at each launch.");
    item.enabled = [] { auto* v = typed<bool>("WuWaControls_MouseAssist"); return v && v->value(); };
    item.get_bool = [] { return VR::get()->get_wuwa_controls().adjustment_on(); };
    item.set_bool = [](bool on) { VR::get()->get_wuwa_controls().set_adjustment(on); };
    item.session_only = true;
    add_keys(item, l3_and_key(btn::LB, "M"));
    return item;
}

// Recenter as L3 + A does: view, horizon and portal, and the seated position when that option is on (Comfort).
Item recenter_action() {
    auto item = action("Recenter view", "Faces the view forward from where you are now, as L3 + A does: the portal too, and "
        "your seated position when L3 + A resets position too is on (Camera page).",
        [] { VR::get()->get_wuwa_controls().recenter_like_shortcut(); });
    add_keys(item, l3_and_key(btn::A, "R"));
    return item;
}

// A treadmill run: on / off, with the run clock in place of On.
Item run_toggle() {
    auto run = make(Kind::Toggle, "Treadmill run",
        "Times your run and saves your route in the game once a second, with a sync flash for OBS videos. With Reality "
        "Runner open, walking starts a run by itself (Controls page).");
    run.session_only = true;
    run.get_bool = [] { return wuwa_run::active(); };
    run.set_bool = [](bool on) {
        const auto profile = Framework::get_persistent_dir();
        if (on) wuwa_run::start(profile, "manual");
        else wuwa_run::end(profile, "manual");
    };
    run.value_text = [] { return wuwa_run::active() ? wuwa_run::clock_text(wuwa_run::totals().duration_ms) : std::string{}; };
    run.status = status_of([] { return VR::get()->get_wuwa_controls().run_status(); });
    run.help_more = "Reality Runner and other treadmills: keep Sharing on Both together and Controller slot on Automatic, so walking "
        "and the VR controllers work at the same time.";
    return run;
}

Item blur_toggle() {
    auto item = setting_toggle("Background blur",
        "The 2D view's background blur, in full VR and on the stereo screen. In full VR the blur is scaled for the headset's "
        "wider lens and the focus follows Close-up match.", "WuWaStereo_DepthOfField");
    item.status = [] {
        auto* on = typed<bool>("WuWaStereo_DepthOfField");
        auto* all = typed<int32_t>("WuWaStereo_EyeEffects");
        return (on && on->value()) || (all && all->value() == 1) ?
            wuwa_l10n::visual(wuwa_ui::format("Both eyes: %s", wuwa_l10n::translate(wuwa_dof_sync::status.load()).c_str())) : std::string{};
    };
    add_keys(item, pad_and_key(keys::triggers_then(keys::press(btn::L3)), vr_key_and('B')));
    return item;
}

// Home: tiles for what you switch while playing (what was Quick, minus the sliders).
Item tile(Item item, const char* label) {
    item.label = label;
    return item;
}

Page home_page() {
    auto* vr = VR::get().get();
    Page page{"Home"};
    page.tiles = true;
    page.items.push_back(view_choice());
    page.items.push_back(camera_choice());
    page.items.push_back(tile(game_ui_toggle(), N_("Game UI")));
    page.items.push_back(portal_toggle());
    page.items.push_back(tile(diorama_toggle(vr), N_("Diorama")));
    page.items.push_back(controllers_toggle(vr));
    page.items.push_back(record_toggle());
    page.items.push_back(tile(recenter_action(), N_("Recenter")));
    for (auto& item : page.items) add_picture(page.title, item);
    return page;
}

// How you see the game: the view, sharpness, and what story scenes do.
Page view_page() {
    Page page{"Views"};
    page.items.push_back(view_choice());
    auto resolution = resolution_choice();
    resolution.help_more = "Full VR draws two large eye images every frame, far more pixels than the stereo screen, so busy scenes such as "
        "dialogue run slower there. A lower resolution is smoother and a little softer.";
    resolution.status = [] {
        auto* vr = VR::get().get();
        return wuwa_l10n::visual(wuwa_ui::format("Each eye: %u x %u pixels. Now about %.0f fps.", vr->get_hmd_width(), vr->get_hmd_height(),
            ImGui::GetIO().Framerate));
    };
    page.items.push_back(std::move(resolution));
    page.items.push_back(blur_toggle());
    page.items.push_back(setting_toggle("Automatic cinematic screen",
        "Switches to a screen while a story video (mono theatre) or a story picture plays, then back to the view you had. "
        "Story scenes keep your view unless Story scenes use says otherwise.", "VR_AutoCinema"));
    auto story = setting_choice("Story scenes use",
        "What automatic switching shows during story scenes and conversations. Keep current view leaves full VR, "
        "the stereo screen or mono as you have it.",
        "VR_AutoStoryPresentation", {"Keep current view", "Stereo screen", "Mono theatre"});
    story.enabled = [] {
        auto* automatic = typed<bool>("VR_AutoCinema");
        return automatic && automatic->value() && typed<int32_t>("VR_AutoStoryPresentation") != nullptr;
    };
    page.items.push_back(std::move(story));

    std::vector<Item> more;
    more.push_back(section("Story scenes"));
    auto pictures = setting_choice("Story pictures use", "What automatic switching shows while a story picture fills the screen.",
        "VR_AutoPicturePresentation", {"Keep current view", "Stereo screen", "Mono theatre"});
    pictures.enabled = [] {
        auto* automatic = typed<bool>("VR_AutoCinema");
        return automatic && automatic->value() && typed<int32_t>("VR_AutoPicturePresentation") != nullptr;
    };
    more.push_back(std::move(pictures));
    more.push_back(setting_toggle("Cinematic scene note",
        "When a letterboxed cinematic camera starts in full VR, a short note in view reminds you of the screen shortcut. "
        "A fallback for when automatic switching misses a scene.", "VR_CinemaHint"));
    more.push_back(setting_toggle("Match cinematic framing",
        "Gives both eyes the same framing during letterboxed scenes. Leave on unless a scene looks cropped.", "VR_CinematicFramingFix"));
    more.push_back(section("Stereo screen and mono theatre"));
    auto lens = setting_choice("Screen lens",
        "Game lens: the stereo screen frames every shot exactly like the 2D view, in 3D. Wide: the fixed 90 degree view used "
        "in older versions.", "VR_WuWaScreenLens", {"Game lens", "Wide 90 degrees"});
    lens.help_more = "Black bars in story scenes on the stereo or mono screen? In WuWa's Graphics settings, set Cutscene Mode to "
        "Full Screen. In full VR they are hidden for you (Views page).";
    more.push_back(std::move(lens));
    more.push_back(setting_slider("3D depth",
        "How strong the 3D is on the stereo screen. 1x matches the headset's eye distance to the lens; 0 is flat.",
        "VR_WuWaScreenDepth", 0.0f, 3.0f, 0.1f, "%.1fx"));
    auto faster = setting_toggle("Faster screens, one picture later",
        "Raises the frame rate on the stereo screen and mono theatre: each picture shows one frame later, so the graphics "
        "card never waits for it. The picture answers the stick a touch later; your head movement does not. Experimental.",
        "VR_WuWaScreenNextFrame");
    faster.enabled = [] {
        auto* wait = typed<bool>("VR_WuWaScreenWait");
        return wait && wait->value() && typed<bool>("VR_WuWaScreenNextFrame") != nullptr;
    };
    more.push_back(std::move(faster));
    more.push_back(section("Background blur"));
    more.push_back(setting_choice("Both eyes get",
        "The game builds one eye from a plain default camera, so that eye misses the shot's camera settings. Blur only copies "
        "the depth of field across; All camera effects also copies grading, vignette, exposure and the rest.",
        "WuWaStereo_EyeEffects", {"Blur only", "All camera effects"}));
    more.push_back(setting_choice("Copy from",
        "Auto uses the eye that has the camera's focus. If both eyes stay sharp or look wrong, try First or Second.",
        "WuWaStereo_DepthOfFieldSource", {"First view", "Second view", "Auto"}));
    more.push_back(setting_slider("Blur strength, full VR", "Multiplies the blur in full VR. 1x is the 2D view's look.",
        "WuWaStereo_DepthOfFieldStrengthFullVR", 0.25f, 4.0f, 0.25f, "%.2fx"));
    more.push_back(setting_slider("Blur strength, screens", "Multiplies the blur on the stereo screen and mono theatre. 1x is the 2D view's look.",
        "WuWaStereo_DepthOfFieldStrength", 0.25f, 4.0f, 0.25f, "%.2fx"));
    more.push_back(section("Fixes: best left on"));
    more.push_back(setting_toggle("Ambient occlusion",
        "Soft contact shadows in corners and under objects. On by default. It keeps the game's own setting and "
        "renders both eyes with a symmetric view, so rocks, hills and roofs shade the same in each eye; the picture is "
        "slightly softer. Off is a little faster.", "WuWaStereo_AmbientOcclusion"));
    more.push_back(setting_toggle("Hide cutscene bars in full VR",
        "With the game's Cutscene Mode on letterbox, black bars cover the world above and below story scenes. In full VR "
        "they are hidden; the stereo and mono screens keep them. Recommended.",
        "WuWaStereo_HideCutsceneBars"));
    more.push_back(setting_toggle("Full ground detail",
        "Keeps the ground near you as detailed as in the flat game, so stone steps and ledges are not covered by dirt "
        "and your feet do not sink in. Full VR only; the stereo and mono screens keep the game's setting. Recommended.",
        "WuWaStereo_FullTerrainDetail"));
    more.push_back(setting_toggle("Same detail distance as the flat game",
        "VR's wide view makes the game switch buildings, rocks and props to simpler models about twice as close to you. "
        "This puts the switch back where the flat game has it. Full VR only. Turn it off if a busy area runs slowly.",
        "WuWaStereo_FlatDetailDistance"));
    more.push_back(setting_toggle("Stop objects blinking on walls",
        "Windows, signs and other things that sit flat on a wall can blink on and off from a distance. This uses the "
        "game's more careful check for what is hidden, so they stay visible. Recommended.",
        "WuWaStereo_SteadyObjects"));
    more.push_back(setting_toggle("Match far detail between eyes",
        "Far trees and props switch detail together in both eyes. Recommended.", "WuWaStereo_SyncEyeLod"));
    more.push_back(setting_toggle("God ray correction",
        "Light shafts in storm skies. On: each eye draws them from its own view, so they stay on the clouds. Off: the game's "
        "own single view.", "VR_WuWaGodRayFix"));
    more.back().status = [] {
        return wuwa_god_ray::install_result.load() < 0
            ? wuwa_l10n::text("God ray correction could not verify this game build and is off. See the diagnostic log.") : std::string{};
    };
    more.push_back(setting_toggle("Reflection correction",
        "Mirrored floors and water. On: each eye gets the reflection from its own place, so it lines up with what stands on "
        "it. Off: the game's own single view. Recommended.", "VR_WuWaPlanarEyeParameters"));
    more.back().status = [] {
        using Now = wuwa_reflection_capture::Now;
        switch (wuwa_reflection_capture::now()) {
        case Now::unverified: return wuwa_l10n::text("Reflection correction stopped or could not verify this game build. See the diagnostic log.");
        case Now::shared: return wuwa_l10n::text("The mirror here is the game's new shared one. Reflection correction leaves it alone.");
        case Now::corrected: return wuwa_l10n::text("A mirror is being corrected here now.");
        case Now::other: return wuwa_l10n::text("The mirror here is of another kind. Reflection correction leaves it alone.");
        case Now::none: return wuwa_l10n::text("No mirror is being drawn here now.");
        default: return std::string{};
        }
    };
    more.push_back(setting_toggle("Refresh far lighting automatically",
        "Refills the far lighting for both eyes after you start, load or teleport, and whenever the game rebuilds it in "
        "one eye only, so distant hills and buildings are lit the same in each eye. Turning it on also refills once. "
        "Each refill pauses the picture for a moment.",
        "WuWaStereo_RefillFarLighting"));
    more.push_back(action("Refill far lighting now",
        "Rebuilds the far lighting for both eyes now. Use it when distant hills or buildings look darker in one eye "
        "than the other. The picture pauses for a moment.", [] { wuwa_clv::request(); }));
    add_more(page, std::move(more));
    return page;
}

// Height rows of the first person and fixed cameras: L3 + Y / X move them.
Item height_slider(const char* help, const char* key, float min, float max, float step, const char* format) {
    auto item = setting_slider("Height", help, key, min, max, step, format);
    add_keys(item, l3_and_key(btn::Y, "E"), N_("Up"));
    add_keys(item, l3_and_key(btn::X, "Q"), N_("Down"));
    return item;
}

Page camera_page() {
    auto* vr = VR::get().get();
    Page page{"Camera"};
    page.items.push_back(camera_choice());
    std::vector<Item> more;
    switch (camera_mode()) {
    case 1: {
        auto distance = setting_slider("Distance", "How far behind your character the camera stays.",
            "WuWaControls_FixedDistance", 0.0f, 1000.0f, 10.0f, "%.0f cm");
        page.items.push_back(std::move(distance));
        page.items.push_back(height_slider("How high above your character the camera sits. "
            "In the game: hold L3 and press Y / X; L3 + Y + X together puts it back to the default.",
            "WuWaControls_FixedHeight", -100.0f, 400.0f, 5.0f, "%.0f cm"));
        page.items.back().picture = "fixed-height";
        break;
    }
    case 2: {
        auto style = setting_choice("Flying style",
            "Polar fly: simple flying. Hover drone: floats and drifts to a stop. Plane: always moves forward. Acro drone: full manual control.",
            "WuWaControls_FreeStyle", {"Polar fly", "Hover drone", "Plane", "Acro drone"});
        // Only the chosen style's settings (owner, 18 Oct: Speed looked like it applied to every style).
        const auto turn = [] {
            return setting_slider("Turn speed", "How fast the right stick turns and tilts the view.",
                "WuWaControls_FreeTurn", 10.0f, 300.0f, 10.0f, "%.0f\xC2\xB0/s");
        };
        switch (free_style()) {
        case 0:
            style.help_more = "Left stick moves where you look, right stick looks. LT rises, LB sinks, "
                "RT flies 3 times faster.";
            page.items.push_back(std::move(style));
            page.items.push_back(setting_slider("Speed", "How fast Polar fly moves.",
                "WuWaControls_FreeSpeed", 50.0f, 3000.0f, 50.0f, "%.1f m/s", 0.01f));
            page.items.push_back(turn());
            more.push_back(section("Freecam"));
            break;
        case 1:
            style.help_more = "Left stick moves level with the ground, right stick looks. LT rises, LB sinks, "
                "RT flies 3 times faster. Let go and it drifts to a hover.";
            page.items.push_back(std::move(style));
            page.items.push_back(setting_slider("Speed", "Top speed of the hover drone.",
                "WuWaControls_FreeSpeed", 50.0f, 3000.0f, 50.0f, "%.1f m/s", 0.01f));
            page.items.push_back(turn());
            page.items.push_back(setting_slider("Drift", "How quickly the drone speeds up and stops. Lower drifts longer.",
                "WuWaControls_DroneResponse", 0.5f, 20.0f, 0.5f, "%.1f"));
            more.push_back(section("Freecam"));
            more.push_back(setting_toggle("Lean the view", "Tilts the view sideways as the drone moves sideways.",
                "WuWaControls_FlightRoll"));
            break;
        case 2:
            style.help_more = "Always flies forward. Right stick pitches and banks, left stick steers. RT speeds "
                "up, LT slows down, RB boosts, LB brakes.";
            page.items.push_back(std::move(style));
            page.items.push_back(setting_slider("Cruise speed", "The plane's speed. RT and LT change it in flight.",
                "WuWaControls_PlaneSpeed", 0.0f, 3000.0f, 50.0f, "%.1f m/s", 0.01f));
            page.items.push_back(setting_slider("Turn speed", "How fast the plane banks, turns and climbs.",
                "WuWaControls_FreeTurn", 10.0f, 300.0f, 10.0f, "%.0f\xC2\xB0/s"));
            more.push_back(section("Freecam"));
            more.push_back(setting_toggle("Bank the view", "Tilts the view with the plane as it banks.",
                "WuWaControls_FlightRoll"));
            break;
        default:
            style.help_more = "Right stick rolls and pitches, left stick turns. Release the throttle, then tap RB "
                "to arm; RB again disarms, LB + RB levels and stops. Gravity and momentum keep acting while armed.";
            page.items.push_back(std::move(style));
            page.items.push_back(setting_choice("Throttle", "Right trigger, or the left stick up and down like a drone radio "
                "(Mode 2; centred is half throttle).", "WuWaControls_AcroThrottle", {"Right trigger", "Left stick (Mode 2)"}));
            page.items.push_back(setting_slider("Roll and pitch rate", "Fastest roll and pitch at full stick.",
                "WuWaControls_AcroRate", 30.0f, 1000.0f, 10.0f, "%.0f\xC2\xB0/s"));
            page.items.push_back(setting_slider("Yaw rate", "Fastest turn at full stick.",
                "WuWaControls_AcroYawRate", 30.0f, 720.0f, 10.0f, "%.0f\xC2\xB0/s"));
            more.push_back(section("Freecam"));
            more.push_back(setting_slider("Expo", "Softens the sticks near the centre for fine control; full stick "
                "still reaches the full rate.", "WuWaControls_AcroExpo", 0.0f, 0.9f, 0.05f, "%.2f"));
            more.push_back(setting_slider("Thrust", "Full throttle as a multiple of the drone's weight.",
                "WuWaControls_AcroThrust", 1.1f, 10.0f, 0.1f, "%.1fx"));
            more.push_back(setting_slider("Air drag", "How quickly the air slows the drone down.",
                "WuWaControls_AcroDrag", 0.0f, 3.0f, 0.05f, "%.2f"));
            more.push_back(setting_slider("Camera tilt", "Camera angle up from the drone's body, like a real FPV "
                "camera. More tilt suits faster flight.", "WuWaControls_AcroTilt", 0.0f, 60.0f, 1.0f, "%.0f\xC2\xB0"));
            more.push_back(setting_toggle("Invert pitch", "Pulling the right stick back pitches down instead of up.",
                "WuWaControls_AcroInvertPitch"));
            break;
        }
        auto leave = action("Leave freecam", "Back to the game camera.", [] {
            if (auto* mode = typed<int32_t>("WuWaControls_CameraMode")) mode->value() = 0;
        });
        add_keys(leave, pad_and_key({keys::press(btn::R3, 2)}, vr_key_and('C')));
        page.items.push_back(std::move(leave));
        auto mouse = setting_slider("Mouse look speed", "How far the view turns as the mouse moves. 1 turns about "
            "40 degrees an inch at 800 dpi.", "WuWaControls_FreeMouse", 0.1f, 5.0f, 0.1f, "%.1f");
        mouse.help_more = free_style() == 2 ?
            N_("Keyboard: W / S speed up and slow down, A / D steer, the mouse pitches and banks, Shift boosts, Ctrl brakes.") :
            free_style() == 3 ?
            N_("Keyboard: W / S raise and lower the throttle (it stays where you leave it), A / D turn, the mouse rolls and "
            "pitches. Lower the throttle, then press Shift to arm; Ctrl stops, Ctrl + Shift levels and stops.") :
            N_("Keyboard: W A S D move, the mouse looks, Space or E rises, Ctrl or Q sinks, Shift speeds up (press it twice "
            "for turbo).");
        more.push_back(std::move(mouse));
        more.push_back(setting_toggle("Collide with the world",
            "Stops the freecam at walls and the ground. Experimental.", "WuWaControls_FreeCollision"));
        break;
    }
    case 3: {
        auto motion = setting_choice("Motion",
            "Comfort keeps your height steady and the horizon level. Animated follows your character's head as it moves. "
            "Full animation also follows its turns (experimental). Custom uses the options in the classic menu.",
            "WuWaControls_FirstMotion", {"Custom", "Comfort", "Animated", "Full animation"});
        add_keys(motion, l3_and_key(btn::Down, "G"), N_("Full animation on / off"));
        page.items.push_back(std::move(motion));
        page.items.push_back(setting_choice("Your body",
            "What you see of your own character. Hiding the head stops it from blocking the view.",
            "WuWaControls_MeshMode", {"Show all", "Hide body", "Hide head", "Hide body, keep shadow", "Hide head, full shadow"}));
        page.items.push_back(height_slider("How far above or below your character's eyes your view sits. "
            "In the game: hold L3 and press Y / X; L3 + Y + X together puts it back to the default.",
            "WuWaControls_FirstUp", -100.0f, 100.0f, 1.0f, "%+.0f cm"));
        page.items.back().picture = "eye-height";
        auto level = setting_toggle("Level horizon", "Keeps the horizon level in first person. Custom motion only.", "WuWaControls_LevelFirstPerson");
        level.enabled = [] {
            auto* motion_value = typed<int32_t>("WuWaControls_FirstMotion");
            return typed<bool>("WuWaControls_LevelFirstPerson") != nullptr && motion_value && motion_value->value() == 0;
        };
        more.push_back(section("First person"));
        more.push_back(std::move(level));
        break;
    }
    default: {
        auto lens = lens_slider();
        lens.help_more = "Game camera follows WuWa's own camera and its dialogue camera work. Close-up match brings you nearer "
            "in zoomed-in shots, so they frame people like the 2D view does.";
        lens.status = [] {
            auto* status = cached("WuWaControls_LensStatus");
            const auto text = status ? status->get() : std::string{};
            if (text.empty()) return std::string{};
            // The script sends parts (an English format and its values); each is translated here.
            const auto shown = wuwa_status_text::lens(text, [](std::string_view english) { return wuwa_l10n::translate_quiet(english); });
            return wuwa_l10n::visual(wuwa_ui::format("Now: %s", shown.c_str()));
        };
        page.items.push_back(std::move(lens));
        auto nudge = story_nudge_toggle();
        nudge.status = [] {
            auto* on = typed<bool>("WuWaControls_StoryNudge");
            if (!on || !on->value()) return std::string{};
            const auto now = VR::get()->get_wuwa_controls().story_nudge_now();
            if (now.empty()) return wuwa_l10n::visual(wuwa_ui::format("Story camera nudge: waiting for a story shot"));
            return wuwa_l10n::visual(wuwa_ui::format("Story camera nudge now: %s cm", now.c_str()));
        };
        add_keys(nudge, l3_and_key(btn::Y, "E"), N_("Nearer"));
        add_keys(nudge, l3_and_key(btn::X, "Q"), N_("Farther"));
        more.push_back(section("Story scenes"));
        more.push_back(std::move(nudge));
        auto hide = near_hide_toggle();
        add_keys(hide, pad_and_key(keys::triggers_then(keys::press(btn::Y)), vr_key_and('N')));
        more.push_back(std::move(hide));
        more.push_back(lens_nearest_slider());
        more.push_back(lens_subject_choice());
        more.push_back(lens_follow_choice());
        more.push_back(near_clip_slider());
        more.push_back(near_hint_toggle());
        more.push_back(story_nudge_keep_choice());
        auto reset = story_nudge_reset();
        add_keys(reset, pad_and_key({keys::hold(btn::L3), keys::press(btn::Y | btn::X)}, {}));
        more.push_back(std::move(reset));
        more.push_back(story_hint_toggle());
        break;
    }
    }
    // Easier on the stomach: up front for the game's own camera, which is the one that swings and tilts.
    auto& calm = camera_mode() == 0 ? page.items : more;
    if (camera_mode() != 0) more.push_back(section("Comfort"));
    calm.push_back(setting_toggle("Smooth camera turns",
        "Smooths the game camera's left / right turns, so quick camera swings feel gentler.", "VR_LerpCameraYaw"));
    calm.push_back(setting_toggle("Smooth camera tilt", "Smooths the game camera's up / down tilt.", "VR_LerpCameraPitch"));
    calm.push_back(setting_toggle("Keep the horizon level",
        "Ignores the game camera's up / down tilt, so only your head looks up and down (decoupled pitch). Steadier, and worth "
        "trying in gravity-flip areas such as Avinoleum.", "VR_DecoupledPitch"));
    page.items.push_back(setting_slider("World scale",
        "How big the world feels. Above 1 the world is smaller and you feel bigger; below 1 it is the other way round. Diorama uses its own scale and leaves this alone.",
        "VR_WorldScale", 0.5f, 2.0f, 0.025f, "%.3fx"));
    if (camera_mode() == 0) more.push_back(section("Comfort"));
    auto hud = setting_toggle("Keep the HUD level too", "Keeps the HUD where you expect it while the horizon is kept level.",
        "VR_DecoupledPitchUIAdjust");
    hud.enabled = [] {
        auto* pitch = typed<bool>("VR_DecoupledPitch");
        return pitch && pitch->value() && typed<bool>("VR_DecoupledPitchUIAdjust") != nullptr;
    };
    more.push_back(std::move(hud));
    // Lelouche, 4 Nov 2026: decoupled pitch for play, the game's framing for its own shots.
    auto scenes = setting_toggle("Game camera tilt in story scenes and ultimates",
        "While the horizon is kept level, story scenes, dialogue and ultimates still use the game camera's up / down tilt, so "
        "those shots stay framed as the game made them. Off: the horizon stays level there too.", "WuWaControls_PitchInScenes");
    scenes.enabled = [] {
        auto* pitch = typed<bool>("VR_DecoupledPitch");
        return pitch && pitch->value();
    };
    more.push_back(std::move(scenes));
    auto level = action("Level the game camera now",
        "Tilts the game camera to level, once. The right stick tilts the camera again as usual.", [] { VR::get()->get_wuwa_controls().request_level_camera(); });
    level.status = status_of([] { return VR::get()->get_wuwa_controls().level_status(); });
    more.push_back(std::move(level));
    more.push_back(setting_slider("Smoothing speed", "Higher follows the game camera more closely.",
        "VR_LerpCameraSpeed", 0.1f, 10.0f, 0.1f, "%.1f"));
    more.push_back(setting_toggle("L3 + A resets position too",
        "Recentering with L3 + A also moves your seated position back to the middle.", "WuWaControls_RecenterPosition"));
    // Hold-RT camera adjustment is off in this menu (the trigger clicks), so the offsets are here.
    more.push_back(section("Camera offset"));
    more.push_back(setting_slider("Forward / back",
        "Moves your viewpoint forward from the game camera. Forward brings dialogue close-ups nearer, closer to how the 2D shot frames them. Applies in normal play too.",
        "VR_CameraForwardOffset", -150.0f, 150.0f, 1.0f, "%+.0f cm"));
    more.push_back(setting_slider("Left / right", "Moves your viewpoint sideways from the game camera.",
        "VR_CameraRightOffset", -150.0f, 150.0f, 1.0f, "%+.0f cm"));
    more.push_back(setting_slider("Up / down", "Moves your viewpoint up or down from the game camera.",
        "VR_CameraUpOffset", -150.0f, 150.0f, 1.0f, "%+.0f cm"));
    more.push_back(action("Reset camera offset", "Sets all three offsets back to 0, the game camera's own position.", [] {
        for (const char* key : {"VR_CameraForwardOffset", "VR_CameraRightOffset", "VR_CameraUpOffset"}) {
            if (auto* v = typed<float>(key)) v->value() = 0.0f;
        }
    }));
    more.push_back(recenter_action());
    // The diorama keeps its own offsets (VR::get_camera_*_offset); these never touch the ones above.
    more.push_back(section("Diorama"));
    more.push_back(setting_slider("Diorama scale",
        "How small the world gets in diorama. 10x is an action-figure view. The diorama has its own camera distance (Camera page).",
        "VR_WuWaDioramaScale", 2.0f, 10.0f, 1.0f, "%.0fx"));
    more.push_back(setting_toggle("Diorama: normal view in ultimates",
        "During an ultimate the world goes back to its normal size and camera for the shot, then the diorama returns.",
        "WuWaControls_DioramaSkillPause"));
    auto diorama_forward = setting_slider("Diorama: forward / back",
        "Where your viewpoint sits in the diorama, from the game camera. Back (minus) moves the miniature farther away.",
        "VR_WuWaDioramaForwardOffset", -1500.0f, 300.0f, 10.0f, "%+.0f cm");
    diorama_forward.help_more = "Used instead of the offsets above while the diorama is on. The diorama makes your eyes "
        "far apart, so a camera that suits normal play puts the character too close and crosses your eyes. "
        "The default, 5 m back, shows it about an arm's length away at 10x. First person keeps your view in your "
        "character's head, with the world made small around you.";
    more.push_back(std::move(diorama_forward));
    more.push_back(setting_slider("Diorama: left / right", "Moves your diorama viewpoint sideways.",
        "VR_WuWaDioramaRightOffset", -300.0f, 300.0f, 5.0f, "%+.0f cm"));
    more.push_back(setting_slider("Diorama: up / down", "Moves your diorama viewpoint up, to look down on the miniature, or down.",
        "VR_WuWaDioramaUpOffset", -300.0f, 600.0f, 5.0f, "%+.0f cm"));
    more.push_back(action("Reset diorama camera", "Back to the diorama defaults: 5 m back, centred. The normal offsets stay as they are.", [] {
        for (const char* key : {"VR_WuWaDioramaForwardOffset", "VR_WuWaDioramaRightOffset", "VR_WuWaDioramaUpOffset"}) {
            if (auto* v = typed<float>(key)) v->value() = v->default_value();
        }
    }));
    (void)vr;
    add_more(page, std::move(more));
    return page;
}


// ---- Shortcuts on other buttons and keys (4.0.2) ----

const char* shortcuts_title(bool keyboard) { return keyboard ? N_("Keyboard shortcuts") : N_("Controller shortcuts"); }

// A button as the controller in use names it, not shaped yet for right-to-left languages.
std::string button_name(int place) {
    const auto device = static_cast<wuwa_pad3d::Device>(wuwa_input_activity::last_device());
    const auto control = shortcut_buttons[place];
    if (control == btn::Down) return wuwa_l10n::translate(N_("D-pad down"));
    if (device == wuwa_pad3d::Device::playstation && control == btn::A) return wuwa_l10n::translate(N_("Cross"));
    if (device == wuwa_pad3d::Device::playstation && control == btn::B) return wuwa_l10n::translate(N_("Circle"));
    const auto name = wuwa_pad3d::control_name(device, control);
    return wuwa_l10n::translate_quiet(name.empty() ? wuwa_shortcut_keys::buttons[place] : name);
}

Page shortcuts_page(bool keyboard) {
    Page page{shortcuts_title(keyboard)};
    page.parent = "Controls";
    page.items.push_back(paragraph(page.title, true));
    page.items.push_back(paragraph(keyboard ? wuwa_shortcut_keys::keyboard_how : wuwa_shortcut_keys::pad_how));
    const auto now = wuwa_shortcut_keys::in_use();
    std::vector<std::string> names;
    if (keyboard) for (const char c : wuwa_shortcut_keys::keys) names.emplace_back(1, c);
    else names.assign(wuwa_shortcut_keys::buttons.begin(), wuwa_shortcut_keys::buttons.end());
    const auto add = [&](const wuwa_shortcut_keys::Shortcut& one, int place) {
        auto row = setting_choice(one.label, one.help, one.key, names);
        Shortcut shown;
        if (keyboard) {
            row.choice_text = [](int i) { return std::string(1, wuwa_shortcut_keys::keys[i]); };
            row.by_key = [set = row.set_int](char c) {
                const int i = wuwa_shortcut_keys::key_place(c);
                if (i < 0) return;
                wuwa_shortcut_keys::end_choice(); // each key pressed is one
                set(i);
            };
            shown.keyboard = keys::vr_key_then(std::string(1, wuwa_shortcut_keys::keys[place]));
        } else {
            row.choice_text = [](int place) { return wuwa_l10n::visual(button_name(place)); };
            row.default_text = [place = one.standard] { return button_name(place); }; // default_line shapes the whole line
            shown.pad = keys::l3_then(shortcut_buttons[place]);
        }
        add_keys(row, std::move(shown));
        rows.push_back({page.title, row});
        page.items.push_back(std::move(row));
    };
    if (keyboard) for (size_t i = 0; i < wuwa_shortcut_keys::keyboard.size(); ++i) add(wuwa_shortcut_keys::keyboard[i], now.on_keyboard[i]);
    else for (size_t i = 0; i < wuwa_shortcut_keys::pad.size(); ++i) add(wuwa_shortcut_keys::pad[i], now.on_pad[i]);
    auto back = action("These shortcuts back to default", "Puts every shortcut on this page back on its first button or key.", [title = page.title] {
        for (const auto& row : rows) if (row.page == title && row.item.reset) row.item.reset();
    });
    back.enabled = [title = page.title] {
        return std::any_of(rows.begin(), rows.end(), [&](const Row& row) { return row.page == title && row.item.is_default && !row.item.is_default(); });
    };
    page.items.push_back(std::move(back));
    return page;
}

// VR controllers, sharing with an Xbox pad or treadmill, treadmill runs and the keyboard. Motion controls will
// join this page.
Page controls_page() {
    auto* vr = VR::get().get();
    Page page{"Controls"};
    auto controllers = controllers_toggle(vr);
    controllers.help_more = "A/B/X/Y keep their labels. Triggers = LT/RT, grips = LB/RB, stick clicks = L3/R3. Left Menu tap = Start; "
        "left grip + Menu tap = View. Both stick clicks open the WuWa VR menu. D-pad actions are not mapped.";
    page.items.push_back(std::move(controllers));
    page.items.push_back(setting_toggle("Walk by default", "Walk instead of run; hold RB for normal speed.", "WuWaControls_PolarWalk"));
    auto vr_key = setting_choice("VR key",
        "The key you hold for the shortcuts. The key left of 1 is ` on US and UK keyboards (^ on German, \xC2\xB2 on "
        "French); it never reaches the game.", "WuWaControls_KeyboardVrKey",
        {"Off", "Key left of 1", "Right Ctrl"});
    vr_key.help_more = "Hold it for half a second to see every shortcut on a card. Insert opens this menu.";
    {
        Shortcut card;
        card.keyboard = {keys::key_long_press("VR", 0.5f)};
        add_keys(vr_key, std::move(card));
    }
    page.items.push_back(std::move(vr_key));
    page.items.push_back(action("Controller shortcuts", "Every shortcut on the controller, and the button it is on. You can change them.",
        [] { state.open = shortcuts_title(false); }));
    page.items.push_back(action("Keyboard shortcuts", "Every shortcut on the keyboard, and the key it is on. You can change them.",
        [] { state.open = shortcuts_title(true); }));

    std::vector<Item> more;
    more.push_back(setting_choice("Sharing with Xbox / treadmill",
        "Both together: buttons combine and each stick follows whichever is pushed further, so treadmill walking keeps "
        "working while you look around with VR. Last used wins: the other waits until you use it. VR only: the Xbox pad "
        "is ignored while VR controllers are on.",
        "VR_WuWaVRControllerStyle", {"Both together", "Last used wins", "VR only (Xbox ignored)"}));
    more.push_back(slot_choice());
    more.push_back(run_toggle());
    more.push_back(setting_toggle("Start and end runs automatically",
        "With Reality Runner open, 10 seconds of walking starts a run and 5 minutes without walking ends it. Your route "
        "is saved in the UEVR profile, wuwa-runs folder.", "WuWaRun_Auto"));
    more.push_back(setting_toggle("Keys fly the freecam",
        "In freecam, W A S D move, the mouse looks, Space / Ctrl rise and sink and Shift speeds up; the game does not "
        "get those keys or the mouse movement meanwhile. Mouse clicks still reach the game.", "WuWaControls_KeyboardFlight"));
    more.push_back(setting_toggle("Keep the mouse in the game window",
        "On: while the game is in front, the mouse stops at the window's edges, as in the flat game, so it cannot slip "
        "onto another monitor. Alt-Tab frees it. Off: the mouse moves freely between monitors.",
        "WuWaControls_KeepMouseInWindow"));
    add_more(page, std::move(more));
    return page;
}

// The HUD, the controls cards, and this menu.
Page hud_page() {
    auto* vr = VR::get().get();
    Page page{"HUD"};
    page.items.push_back(setting_slider("HUD size", "How large the game's HUD and menus appear.", "UI_Size", 0.5f, 5.0f, 0.05f, "%.2f"));
    page.items.push_back(setting_slider("HUD distance", "How far away the HUD sits. Its stereo depth follows this distance.",
        "UI_Distance", 0.5f, 6.0f, 0.1f, "%.1f m"));
    page.items.push_back(setting_toggle("HUD follows your head",
        "On: the HUD stays in front of your eyes. Off: it stays put in the world and you look at it.", "UI_FollowView"));
    auto cards = setting_toggle("Controls cards",
        "Hold L3, or LT + RT, for half a second: a card rises under your view and shows what each button does, lighting "
        "each one as you press it. Let go and it sinks away. On the keyboard, hold the VR key (` by default).", "WuWaControls_Cards");
    {
        Shortcut l3_card;
        l3_card.pad = {keys::long_press(btn::L3, 0.5f)};
        l3_card.keyboard = {keys::key_long_press("VR", 0.5f)};
        add_keys(cards, std::move(l3_card), N_("Buttons card"));
        Shortcut views_card;
        views_card.pad = {keys::long_press(btn::LT | btn::RT, 0.5f)};
        add_keys(cards, std::move(views_card), N_("Views card"));
    }
    page.items.push_back(std::move(cards));
    page.items.push_back(language_choice());
    std::vector<Item> more;
    more.push_back(section("HUD"));
    more.push_back(game_ui_toggle());
    more.push_back(mouse_mode_toggle());
    // 16:9 (default) or the taller 1.2.2 layout. A switch moves the hooks and the panel
    // at once; the game's UI scaler keeps its old size until a layout refresh, so one is
    // asked for right away (Comfort.lua hud_refresh, as after a view change).
    if (wuwa_lgui_viewport::installed()) {
        auto layout = make(Kind::Toggle, "16:9 UI layout",
            "On: full VR lays out the HUD and menus like the flat game (16:9): round icons, story pictures whole, and the "
            "mouse hits what it points at. Off: 1.2.2's taller layout, where the Terminal fits on one page and the "
            "character screen's floor reflection keeps updating, but icons look flatter (HUD shape) and the mouse can miss.");
        layout.get_bool = [] { return VR::get()->is_wuwa_ui_window_size_enabled(); };
        layout.set_bool = [](bool on) {
            if (auto* value = typed<bool>("VR_WuWaUiWindowSize")) value->value() = on;
            if (auto* request = cached("WuWaControls_ResetHudAspect")) request->set("true");
        };
        const auto standard = [] { auto* value = typed<bool>("VR_WuWaUiWindowSize"); return !value || default_of("VR_WuWaUiWindowSize", *value); };
        layout.default_text = [standard] { return std::string{standard() ? "On" : "Off"}; };
        layout.is_default = [standard] { return VR::get()->is_wuwa_ui_window_size_enabled() == standard(); };
        layout.reset = [set = layout.set_bool, standard] { set(standard()); };
        more.push_back(std::move(layout));
        auto story = setting_toggle("Story scenes in 16:9",
            "With the 16:9 layout off: every conversation (story scenes and chats with people in the world) and story "
            "videos switch to 16:9 while they play, so story pictures show whole, then the taller layout comes back. "
            "Follows the game's own dialogue state, so it works with any controls and with the game UI hidden.",
            "VR_WuWaUiStoryWindowSize");
        story.enabled = [] {
            return !VR::get()->is_wuwa_ui_window_size_enabled() && typed<bool>("VR_WuWaUiStoryWindowSize") != nullptr;
        };
        more.push_back(std::move(story));
        auto character = setting_toggle("Character screen in the taller layout",
            "With the 16:9 layout on: the character screen (Resonators) uses the taller layout while it is open, so its "
            "floor reflection keeps showing the current character, then 16:9 comes back. Its icons look flatter there "
            "and the mouse can miss.", "VR_WuWaUiCharacterTall");
        character.enabled = [] {
            return VR::get()->is_wuwa_ui_window_size_enabled() && typed<bool>("VR_WuWaUiCharacterTall") != nullptr;
        };
        more.push_back(std::move(character));
    }
    // Only needed when the game lays out full VR's HUD at the eye's shape: with the
    // 16:9 layout the HUD is the flat game's 16:9 (WuWaLguiViewport.hpp).
    if (!wuwa_lgui_viewport::installed() || !VR::get()->is_wuwa_ui_window_size_enabled()) {
        more.push_back(setting_slider("HUD shape (full VR)",
            "In full VR the game lays out its HUD for a 4:3 screen, which then looks squashed; 1.33 undoes that. Raise it if round "
            "icons still look like flat ovals. The stereo screen and mono theatre always keep the game's own shape.",
            "UI_WuWaHudShape", 0.5f, 2.0f, 0.01f, "%.2f"));
        more.push_back(action("Reset HUD shape", "Back to 1.33, the full VR default.", [] {
            if (auto* v = typed<float>("UI_WuWaHudShape")) v->value() = 4.0f / 3.0f;
        }));
    }
    more.push_back(setting_slider("Up / down", "Moves the HUD up or down.", "UI_Y_Offset", -1.5f, 1.5f, 0.05f, "%+.2f m"));
    more.push_back(setting_slider("Left / right", "Moves the HUD sideways.", "UI_X_Offset", -1.5f, 1.5f, 0.05f, "%+.2f m"));
    auto refresh = action("Refresh HUD layout",
        "Asks the game to lay out its HUD again. Try it if the HUD looks stretched or cut off after switching views.", [] {
            if (auto* request = cached("WuWaControls_ResetHudAspect")) request->set("true");
        });
    refresh.status = status_of([] {
        // A plain summary; the script logs the technical status in full ("WuWaHud: ...").
        auto* status = cached("WuWaControls_HudAspectStatus");
        return std::string{wuwa_status_text::hud_refresh(status ? status->get() : std::string{})};
    });
    more.push_back(std::move(refresh));
    more.push_back(section("Controls cards"));
    auto pin = setting_toggle("Keep the controls card open",
        "Shows the L3 card without holding anything.",
        "WuWaControls_PinCard");
    add_keys(pin, l3_and_key(btn::Menu, "K"));
    more.push_back(std::move(pin));
    more.push_back(setting_slider("Card size", "How wide the controls card is.", "WuWaControls_CardWidth", 0.5f, 1.6f, 0.05f, "%.2f m"));
    more.push_back(setting_choice("Card place",
        "Below your view, or above it if the card is in your way down there. Card height sets how far from your line "
        "of sight.", "WuWaControls_CardPlace", {"Below your view", "Above your view"}));
    more.push_back(setting_slider("Card height",
        "Degrees from your line of sight, below or above it (Card place). More puts the card farther out of the way "
        "of the HUD.",
        "WuWaControls_CardBelow", 15.0f, 75.0f, 1.0f, "%.0f\xC2\xB0"));
    more.push_back(setting_slider("Card distance", "How far away the card is.", "WuWaControls_CardDistance",
        0.5f, 1.5f, 0.05f, "%.2f m"));
    more.push_back(setting_toggle("View hints",
        "After you switch views, a line shows for 3 seconds with how to go on or come back. It switches itself off after 5 switches.",
        "WuWaControls_ViewHints"));
    more.push_back(section("This menu"));
    more.push_back(action("VR setup",
        "The first-launch questions again: camera, background blur, camera tilt and story scenes. Each answer takes "
        "effect at once.", [] { start_setup_run(false); }));
    auto move = action("Move menu",
        "Point with a controller and pull the trigger to put it down. Or use a stick, the D-pad or the arrow keys, with "
        "the right stick or Page Up / Down for distance; A or Enter puts it down. Mouse: drag with the right button at "
        "any time.", [] { start_moving_menu(); });
    move.status = status_of([vr] { return vr->menu_pointer_status(); });
    add_keys(move, pad_and_key({keys::press(btn::Y)}, {keys::key_press("M")}));
    more.push_back(std::move(move));
    // Off: nothing is written to config.txt this launch (WuWaConfigSave.hpp); the header shows NOT SAVING.
    auto saving = make(Kind::Toggle, "Save changes for next time",
        "On: every change is saved within about two seconds. Off: try things freely; nothing is saved, and the "
        "game starts with your saved settings next time. Turning it back on saves what you have now. For each setting, "
        "the help at the bottom says whether it is saved and what its default is.");
    saving.get_bool = [] { return !wuwa_config_save::paused.load(); };
    saving.set_bool = [](bool on) {
        if (!on && !wuwa_config_save::paused.load()) g_framework->save_config(); // what was changed until now stays
        wuwa_config_save::paused.store(!on);
    };
    saving.session_only = true;
    more.push_back(std::move(saving));
    more.push_back(setting_slider("Menu size", "How much of its layer this menu fills. Smaller also reads as further away.",
        "VR_WuWaVrMenuSize", 0.4f, 1.0f, 0.05f, "%.2f"));
    more.push_back(setting_slider("Menu distance", "How far away this menu floats. UEVR's classic window uses the same distance.",
        "UI_Framework_Distance", 0.8f, 4.0f, 0.1f, "%.1f m"));
    more.push_back(menu_place_choice());
    more.push_back(menu_angle_slider("Menu left / right", "Degrees to the right of straight ahead (left is negative).", false));
    more.push_back(menu_angle_slider("Menu up / down", "Degrees above straight ahead (below is negative).", true));
    more.push_back(action("All settings (classic UEVR menu)",
        "Opens UEVR's full settings window. Every setting here edits the same values.", [] { classic = true; }));
    auto use = setting_toggle("Use this menu when opening UEVR",
        "Off: UEVR opens its classic window, as before. You can turn this menu back on under VR > WuWa Controls.", "VR_WuWaVrMenu");
    use.set_bool = [](bool on) {
        if (auto* v = typed<bool>("VR_WuWaVrMenu")) v->value() = on;
        if (!on) classic = true;
    };
    add_keys(use, pad_and_key({keys::press(btn::L3 | btn::R3)}, {keys::key_press("Insert")}), N_("Open this menu"));
    more.push_back(std::move(use));
    add_more(page, std::move(more));
    return page;
}


// 1.2.6: the microphone for recordings, by name from the launcher's list, saved as its Windows ID so the choice
// stays when the list changes. One that is not plugged in now shows as not connected; recording then says so.
Item microphone_choice() {
    auto item = make(Kind::Choice, "Microphone",
        "Your voice in the video, mixed with the game sound. Off records no microphone. Windows default is the "
        "microphone Windows records from. The list comes from the WuWa VR app. SteamVR recordings only.");
    std::vector<std::string> ids{"", "default"};
    item.choices = {N_("Off"), N_("Windows default microphone")};
    for (const auto& mic : VR::get()->get_wuwa_controls().menu_microphones()) {
        ids.push_back(mic.id);
        item.choices.push_back(mic.name);
    }
    auto* saved = typed<std::string>("WuWaRecording_Microphone");
    const bool missing = saved && std::find(ids.begin(), ids.end(), saved->value()) == ids.end();
    if (missing) {
        ids.push_back(saved->value());
        item.choices.push_back(N_("Chosen microphone (not connected)"));
    }
    const int names_end = static_cast<int>(item.choices.size()) - (missing ? 1 : 0);
    item.choice_text = [choices = item.choices, names_end](int i) {
        // Device names as they are; the rest is English to translate.
        return i >= 2 && i < names_end ? wuwa_l10n::visual(choices[i]) : wuwa_l10n::text(choices[i]);
    };
    item.enabled = [] { return typed<std::string>("WuWaRecording_Microphone") != nullptr; };
    item.get_int = [ids] {
        auto* v = typed<std::string>("WuWaRecording_Microphone");
        const auto at = std::find(ids.begin(), ids.end(), v ? v->value() : std::string{});
        return at == ids.end() ? 0 : static_cast<int>(at - ids.begin());
    };
    item.set_int = [ids](int value) {
        if (auto* v = typed<std::string>("WuWaRecording_Microphone")) v->value() = ids[std::clamp(value, 0, static_cast<int>(ids.size()) - 1)];
    };
    item.default_text = [] { return std::string{"Off"}; };
    item.is_default = [] { auto* v = typed<std::string>("WuWaRecording_Microphone"); return !v || v->value().empty(); };
    item.reset = [] { if (auto* v = typed<std::string>("WuWaRecording_Microphone")) v->value().clear(); };
    return item;
}

Page record_page() {
    Page page{"Record"};
    page.items.push_back(record_toggle());
    auto hide_ids = make(Kind::Toggle, "Hide player IDs",
        "The game doesn't draw your UID: not in the corner, and not in the ESC menu, your profile, the friends list, the "
        "shop or photo mode. It works in every view, also for OBS and other recorders. Watch a video before you share it: "
        "other names, chat and photos you took earlier are not hidden.");
    hide_ids.enabled = [] { return typed<int32_t>("WuWaPrivacy_Mode") != nullptr; };
    hide_ids.get_bool = [] { auto* v = typed<int32_t>("WuWaPrivacy_Mode"); return v && v->value() > 0; };
    hide_ids.set_bool = [](bool on) { if (auto* v = typed<int32_t>("WuWaPrivacy_Mode")) v->value() = on ? 1 : 0; };
    hide_ids.default_text = [] { return std::string{"On"}; };
    hide_ids.is_default = [] { auto* v = typed<int32_t>("WuWaPrivacy_Mode"); return !v || v->value() > 0; };
    hide_ids.reset = [] { if (auto* v = typed<int32_t>("WuWaPrivacy_Mode")) v->value() = 1; };
    page.items.push_back(std::move(hide_ids));
    page.items.push_back(setting_choice("Video style",
        "Side by side: both eyes, the whole view of each. Left or right eye: that eye's whole view as one video, as "
        "wide as side by side, at the game's own frame rate, not steadied; picture size is its width. Showcase: the "
        "left eye as a normal 16:9 video, steadied, with the HUD where you see it, a little narrower; 720, 1024, 1280 "
        "or 2048 px gives 720p, 1080p, 1440p or 2160p. The eye and showcase videos need SteamVR.",
        "WuWaRecording_Style", {"Both eyes, side by side", "Showcase: one eye, steady, 16:9", "Left eye, whole view",
                                "Right eye, whole view"}));
    page.items.push_back(setting_toggle("Record sound",
        "Everything your PC plays goes into the video: the game, and also voice chat and notifications. "
        "SteamVR recordings only.", "WuWaRecording_Sound"));
    page.items.push_back(microphone_choice());

    std::vector<Item> more;
    more.push_back(section("Report a problem"));
    auto kind = make(Kind::Choice, "What happened", "Left / right picks the kind of problem.");
    kind.help_more = "Pick what went wrong and save. The time, the video position and your settings go into the wuwa-reports "
        "folder of the UEVR profile. Share it together with the video.";
    kind.session_only = true;
    kind.get_int = [] { return report_kind; };
    kind.set_int = [](int value) { report_kind = value; };
    kind.choices = {"Just mark the moment", "Black bars", "Eyes don't match", "HUD or menu", "Camera position",
        "Stutter or freeze", "Controls", "Something else"};
    const auto choices = kind.choices;
    more.push_back(std::move(kind));
    auto save = action("Save report", "Saves the report now. Recording first makes it easy to find in the video.",
        [choices] { save_report(choices[std::clamp(report_kind, 0, static_cast<int>(choices.size()) - 1)]); });
    save.status = status_of([] { return report_status; });
    more.push_back(std::move(save));
    more.push_back(section("Video"));
    auto profile = setting_toggle("Hide player IDs in menus too", "Off: the ID is hidden in the corner of the HUD only, so you can read it in the ESC menu "
        "or on your profile.", "WuWaPrivacy_ProfileID");
    profile.enabled = [] {
        auto* hide = typed<int32_t>("WuWaPrivacy_Mode");
        return hide && hide->value() > 0 && typed<bool>("WuWaPrivacy_ProfileID") != nullptr;
    };
    more.push_back(std::move(profile));
    {
        auto height = setting_slider("Showcase view height",
            "Where the showcase video looks, in degrees from where your head points. People look a little below "
            "that, so the default is 12 below. Lower shows more ground, higher more sky.",
            "WuWaRecording_ShowcasePitch", -40.0f, 20.0f, 1.0f, "%.0f\xC2\xB0");
        height.enabled = [] { auto* style = typed<int32_t>("WuWaRecording_Style"); return style && style->value() == 1; };
        more.push_back(std::move(height));
    }
    more.push_back(setting_choice("Frame rate", "Frames per second in the video.", "WuWaRecording_FPS", {"30 fps", "45 fps", "60 fps"}));
    more.push_back(setting_choice("Picture size", "Width per eye. Larger is sharper and makes bigger files. "
        "1536 and 2048 px need SteamVR; at 2048 px, 30 or 45 fps keeps up best.",
        "WuWaRecording_Width", {"720 px", "1024 px", "1280 px", "1536 px", "2048 px"}));
    more.push_back(setting_toggle("Stop if the game slows down",
        "Ends the recording when the game itself runs slower than the rate below for the time below, and warns you: a "
        "sound, a notice here and a window on the desktop. A PC near its limits can otherwise sink to a few frames a "
        "second while recording and stay there. What was recorded is kept.", "WuWaRecording_SlowStop"));
    {
        auto rate = setting_slider("Slower than",
            "The game's own frame rate that counts as too slow, on average. In VR it usually runs at 25 to 40 fps while "
            "recording.", "WuWaRecording_SlowFps", 1.0f, 20.0f, 1.0f, "%.0f fps");
        rate.enabled = [] { auto* on = typed<bool>("WuWaRecording_SlowStop"); return on && on->value(); };
        more.push_back(std::move(rate));
        auto time = setting_slider("For this long",
            "How long the game must stay that slow, on average. Loading screens can freeze it for up to about 10 seconds; "
            "time when SteamVR shows something else does not count.", "WuWaRecording_SlowSeconds", 5.0f, 60.0f, 5.0f, "%.0f s");
        time.enabled = [] { auto* on = typed<bool>("WuWaRecording_SlowStop"); return on && on->value(); };
        more.push_back(std::move(time));
    }
    {
        more.push_back(section("Sound"));
        auto volume = setting_slider("Microphone volume",
            "How loud your voice is in the video. At 100 it is as the microphone gives it; raise it if your voice is quiet "
            "next to the game.",
            "WuWaRecording_MicVolume", 0.0f, 300.0f, 10.0f, "%.0f%%");
        volume.enabled = [] { auto* mic = typed<std::string>("WuWaRecording_Microphone"); return mic && !mic->value().empty(); };
        more.push_back(std::move(volume));
        auto files = setting_toggle("Separate sound files",
            "Besides the video with everything mixed, saves each sound alone next to it: game.wav (everything the PC "
            "plays) and microphone.wav (your voice), at the video's timing. In an edit you can then change either level "
            "or leave one out. About 60 MB per 5 minutes.",
            "WuWaRecording_SoundFiles");
        files.enabled = [] {
            auto* sound = typed<bool>("WuWaRecording_Sound");
            auto* mic = typed<std::string>("WuWaRecording_Microphone");
            return typed<bool>("WuWaRecording_SoundFiles") && ((sound && sound->value()) || (mic && !mic->value().empty()));
        };
        more.push_back(std::move(files));
    }
    more.push_back(section("Notes saved with the video"));
    more.push_back(setting_toggle("Camera and controller data",
        "Saves the camera and controller movement next to the video, to help find what went wrong.", "WuWaRecording_Telemetry"));
    {
        auto scene = setting_toggle("Scene info",
            "Saves what the game shows while you record (the quest and its step, dialogue lines with who speaks, "
            "place names and banners, the map and your character) as scene.txt next to the video, so you can find a "
            "moment by what was said. Your UID is never saved. Needs Camera and controller data.",
            "WuWaRecording_SceneInfo");
        scene.enabled = [] { auto* on = typed<bool>("WuWaRecording_Telemetry"); return on && on->value(); };
        more.push_back(std::move(scene));
    }
    more.push_back(section("Desktop window"));
    more.push_back(setting_choice("HUD in the desktop window",
        "As in the headset: the HUD sits where you see it in VR, at its distance and size. Flat: the HUD fills the "
        "window like on a monitor, a steady reference while you play. Full VR only; the stereo screen and mono theatre "
        "always show it flat.",
        "WuWaRecording_DesktopHud", {"As in the headset", "Flat, like a monitor"}));
    more.push_back(setting_toggle("Steady desktop window",
        "Smooths head shake out of the game window for OBS recordings. The window then trails quick head turns a "
        "little, so leave it off while you play. The headset image is not changed.", "WuWaRecording_SteadyWindow"));
    auto steadiness = setting_slider("Steadiness", "Seconds of smoothing in the steady desktop window. More is calmer "
        "and trails turns more.", "WuWaRecording_SteadySeconds", 0.05f, 1.0f, 0.05f, "%.2f s");
    steadiness.enabled = [] { auto* on = typed<bool>("WuWaRecording_SteadyWindow"); return on && on->value(); };
    more.push_back(std::move(steadiness));
    add_more(page, std::move(more));
    return page;
}

// ---- Help ----
// Owner, 28 Dec 2026: "the amount of settings we have in wuwa vr menu bit overwhelming but they are useful". Players know
// what bothers them, not which setting it is: a tile per problem opens the few settings that help, best first.

constexpr const char* changed_title = N_("What I changed");
std::vector<std::string> changed{}; // "page/label" of the rows that differed when the list was opened; they stay on it
// Brings back what Put everything back replaced, by row. It stays until the game closes: people close the menu to look.
std::map<std::string, std::function<void()>> undo{};
std::string undo_since; // when that was, as shown
double asked_since{-1.0e9}; // Put everything back asks once more
bool copy_failed{};

std::string name_of(const Row& row) { return row.page + "/" + row.item.label; }
// The notes that go off by themselves after a few times are not a change of the player's.
bool turns_itself_off(const Item& item) {
    return item.key == "WuWaControls_ViewHints" || item.key == "WuWaControls_NearHint" || item.key == "WuWaControls_StoryNudgeHint";
}
bool differs(const Item& item) { return item.reset && item.is_default && !turns_itself_off(item) && !item.is_default(); }
bool listed(const std::string& name) { return std::find(changed.begin(), changed.end(), name) != changed.end(); }
int changed_count(bool on_list) {
    return static_cast<int>(std::count_if(rows.begin(), rows.end(), [&](const Row& row) { return differs(row.item) && (!on_list || listed(name_of(row))); }));
}
void list_changed() {
    for (const auto& row : rows) if (differs(row.item) && !listed(name_of(row))) changed.push_back(name_of(row));
}
void open_changed() {
    changed.clear();
    list_changed();
    asked_since = -1.0e9;
    copy_failed = false;
    state.open = changed_title;
}

// How to give a row back the value it has now. Exactly, not as the row shows it (a render resolution of 150% is not one of
// its steps), and the player's own value while something else holds the setting for a while (WuWaAutoSave.hpp).
std::function<void()> way_back(const Item& item) {
    if (item.keep) return item.keep();
    std::function<void()> by_row;
    if (item.kind == Kind::Toggle && item.get_bool && item.set_bool) by_row = [set = item.set_bool, was = item.get_bool()] { set(was); };
    else if (item.kind == Kind::Choice && item.get_int && item.set_int) by_row = [set = item.set_int, was = item.get_int()] { set(was); };
    else if (item.kind == Kind::Slider && item.get_float && item.set_float) by_row = [set = item.set_float, was = item.get_float()] { set(was); };
    if (!by_row || item.key.empty()) return by_row;
    const auto setting = [key = item.key]() -> IModValue* { return key == "OpenXR_ResolutionScale" ? resolution_scale() : find(key); };
    auto* now = setting();
    if (!now) return by_row;
    auto was = now->get();
    if (auto own = wuwa_auto_save::temporary().own(item.key, was)) was = std::move(*own);
    return [by_row, setting, was] { by_row(); if (auto* value = setting()) value->set(was); };
}

// Only what the list shows. A copy of the settings goes to the profile folder first (WuWaSettingsReset.hpp), so they can
// also come back after a restart.
void put_everything_back() {
    const double waited = seconds() - asked_since;
    if (waited > 6.0) { asked_since = seconds(); return; }
    if (waited < 0.5) return; // a double press is not a second answer
    asked_since = -1.0e9;
    copy_failed = !g_framework->keep_settings();
    if (copy_failed) return;
    // Undo means this press alone. What an earlier press replaced is in its own copy in the profile folder.
    decltype(undo) replaced;
    for (const auto& row : rows) {
        if (!differs(row.item) || !listed(name_of(row))) continue;
        auto back = way_back(row.item);
        if (!back) continue; // no way back: left as it is
        replaced[name_of(row)] = std::move(back);
        row.item.reset();
    }
    if (replaced.empty()) return;
    undo = std::move(replaced);
    undo_since = local_time().substr(0, 5);
}

Page changed_page() {
    Page page{changed_title};
    page.parent = "Help";
    page.items.push_back(paragraph(changed_title, true));
    auto none = paragraph(N_("Nothing here: the settings for this camera are at their defaults."));
    none.visible = [] { return changed.empty(); };
    page.items.push_back(std::move(none));
    auto back = action("Put everything back", "Sets everything on this list back to its default. A copy of your settings is kept first, and you "
        "can undo it here.", [] { put_everything_back(); });
    back.visible = [] { return changed_count(true) > 0; };
    back.value_text = [] {
        return seconds() - asked_since <= 6.0 ? wuwa_l10n::text(N_("Press again to do it")) : wuwa_l10n::visual(wuwa_ui::format(N_("%d settings"), changed_count(true)));
    };
    back.status = [] { return copy_failed ? wuwa_l10n::text(N_("Nothing was changed: a copy of your settings could not be written.")) : std::string{}; };
    page.items.push_back(std::move(back));
    auto again = action("Undo: bring my settings back", "Sets everything back to how it was before you pressed Put everything back.", [] {
        copy_failed = !g_framework->keep_settings(); // what was changed since then goes into a copy first
        if (copy_failed) return;
        for (const auto& [name, bring_back] : undo) bring_back();
        undo.clear();
        list_changed(); // to be seen again, also when the page was opened after the reset
    });
    again.value_text = [] { return undo_since; };
    again.status = [] { return copy_failed ? wuwa_l10n::text(N_("Nothing was changed: a copy of your settings could not be written.")) : std::string{}; };
    again.visible = [] { return !undo.empty(); };
    page.items.push_back(std::move(again));
    std::string of_page;
    for (const auto& row : rows) {
        if (!row.item.reset || !row.item.is_default) continue;
        if (row.page != of_page) {
            of_page = row.page;
            auto heading = section(N_("Views"));
            heading.label = of_page;
            heading.visible = [of_page] { return std::any_of(changed.begin(), changed.end(), [&](const std::string& name) { return name.starts_with(of_page + "/"); }); };
            page.items.push_back(std::move(heading));
        }
        auto item = row.item;
        item.visible = [name = row.page + "/" + row.item.label, earlier = row.item.visible] { return listed(name) && (!earlier || earlier()); };
        page.items.push_back(std::move(item));
    }
    return page;
}

struct Problem {
    const char* title;
    const char* help;
    const char* lead;
    std::vector<std::pair<const char*, const char*>> rows; // page, label
    const char* picture; // the trouble, and without it (WuWaMenuPictures.cpp)
};
const std::vector<Problem>& problems() {
    static const char* try_these = N_("Try these from the top. Each one works at once, so you can see the difference right away.");
    // Which troubles, and in which order: three lists made apart (our own reports, public pages, a newcomer's first hour),
    // then two judges who did not see each other's choice (29 Dec 2026). They named the same seven. Someone who had never
    // seen the page then looked for twelve troubles: nine found at once, and three changes for the rest (blurry has no tile,
    // the world's size, small subtitles).
    static const std::vector<Problem> list{
        {N_("My eyes don't match"), N_("Something shows in one eye only, blinks, or looks different in each eye."), try_these,
            {{"Views", "Refill far lighting now"}, {"Views", "Match far detail between eyes"}, {"Views", "Both eyes get"}, {"Views", "Reflection correction"}, {"Views", "God ray correction"},
                {"Views", "Stop objects blinking on walls"}}, "eye-detail"},
        {N_("The HUD or a menu looks wrong"), N_("Squashed, too small, too far away, or in the way."), try_these,
            {{"HUD", "16:9 UI layout"}, {"HUD", "HUD shape (full VR)"}, {"HUD", "HUD size"}, {"HUD", "HUD distance"}, {"HUD", "HUD follows your head"}, {"HUD", "Refresh HUD layout"}}, "hud-read"},
        {N_("Story scenes look wrong"), N_("Faces too near or too far, someone in the way, or black bars."), try_these,
            {{"Views", "Hide cutscene bars in full VR"}, {"Camera", "Close-up match"}, {"Camera", "Hide characters at your eyes"}, {"HUD", "HUD size"}, {"Views", "Story scenes use"},
                {"Views", "Automatic cinematic screen"}}, "in-the-way"},
        {N_("It's slow or blurry"), N_("The picture stutters or looks soft. The first setting trades one for the other."),
            N_("Try these from the top. The first one shows your frame rate while you change it."),
            {{"Views", "Render resolution"}, {"Views", "Background blur"}, {"Views", "View mode"}, {"Views", "Same detail distance as the flat game"}, {"Views", "Ambient occlusion"}, {"Views", "Faster screens, one picture later"}}, "slow"},
        {N_("My position or size is wrong"), N_("Face forward again, move your viewpoint up or down, or change how big the world feels."), try_these,
            {{"Camera", "Recenter view"}, {"Camera", "Reset camera offset"}, {"Camera", "Up / down"}, {"Camera", "Forward / back"}, {"Camera", "World scale"}, {"Camera", "L3 + A resets position too"}}, "recenter"},
        {N_("My controls don't work"), N_("The game ignores the controller, the keys or the mouse."),
            N_("First press Alt once: after you switch windows, the game can miss button pairs such as LB + Y. Then try these from the top."),
            {{"HUD", "HUD / mouse mode"}, {"Controls", "VR controllers"}, {"Controls", "Sharing with Xbox / treadmill"}, {"Controls", "Controller slot"}, {"Controls", "Keep the mouse in the game window"}, {"Controls", "VR key"}}, "pad"},
        {N_("I feel sick"), N_("Smoother camera turns and tilt, a level horizon, or the calmer stereo screen."), try_these,
            {{"Camera", "Keep the horizon level"}, {"Camera", "Smooth camera turns"}, {"Camera", "Smooth camera tilt"}, {"Camera", "Game camera tilt in story scenes and ultimates"}, {"Views", "View mode"}}, "smooth"},
    };
    return list;
}

const Item* find_row(const std::string& page, const std::string& label) {
    for (const auto& row : rows) if (row.page == page && row.item.label == label) return &row.item;
    return nullptr; // not with this camera
}

// The settings for one problem. They are the same rows as on their own pages.
Page problem_page(const Problem& problem) {
    Page page{problem.title};
    page.parent = "Help";
    page.items.push_back(paragraph(problem.title, true));
    page.items.push_back(paragraph(problem.lead));
    for (const auto& [from, label] : problem.rows) if (const auto* row = find_row(from, label)) page.items.push_back(*row);
    return page;
}

Page help_page() {
    Page page{"Help"};
    page.tiles = true;
    page.heading = N_("What's bothering you?");
    page.note = N_("The game crashes? No setting fixes that. Get the newest WuWa VR, or save a report on the Record page.");
    for (const auto& problem : problems()) {
        auto tile = action(problem.title, problem.help, [title = problem.title] { state.open = title; });
        tile.big = true;
        tile.picture = problem.picture;
        const int count = static_cast<int>(std::count_if(problem.rows.begin(), problem.rows.end(), [](const auto& row) { return find_row(row.first, row.second) != nullptr; }));
        tile.value_text = [count] { return wuwa_l10n::visual(wuwa_ui::format(N_("%d settings"), count)); };
        page.items.push_back(std::move(tile));
    }
    auto mine = action(N_("See or undo my changes"), N_("Every setting in this menu that differs from its default. Put one back, or all of them."), [] { open_changed(); });
    mine.big = true;
    mine.value_text = [] { return wuwa_l10n::visual(wuwa_ui::format(N_("%d settings"), changed_count(false))); };
    page.items.push_back(std::move(mine));
    return page;
}

Page test_page() {
    Page page{"Test"};
    const auto* plan = steps.plan();
    if (!plan) return page;
    auto head = paragraph(plan->title, true);
    head.value_text = [] {
        return steps.finished() ? std::string{"·  finished"}
                                : "·  step " + std::to_string(steps.index() + 1) + " of " + std::to_string(steps.count());
    };
    page.items.push_back(std::move(head));

    // Free navigation: left / right moves between steps without answering.
    auto navigator = make(Kind::Choice, "Step", "Left / right moves between steps without answering. Your answers stay saved.");
    for (int i = 0; i < steps.count(); ++i) navigator.choices.push_back(std::to_string(i + 1) + " / " + std::to_string(steps.count()));
    if (steps.finished()) navigator.choices.push_back("Done");
    navigator.get_int = [] { return steps.index(); };
    navigator.set_int = [](int value) { steps.go(value, unix_ms(), settings_access()); };
    page.items.push_back(std::move(navigator));

    if (!plan->scene.empty()) page.items.push_back(paragraph("Where: " + plan->scene));
    if (const auto* step = steps.step()) {
        page.items.push_back(paragraph(step->title, true));
        if (!step->action.empty()) page.items.push_back(paragraph("Do: " + step->action));
        if (!step->expect.empty()) page.items.push_back(paragraph("Expect: " + step->expect));
        if (const auto earlier = steps.answer_for(steps.index()); !earlier.empty()) {
            page.items.push_back(paragraph("Your answer: " + earlier + ". Answer again to change it."));
        }
        for (const auto& answer : step->answers) {
            page.items.push_back(action(answer, "Saves this answer with the settings now in use, then shows the next step.",
                [answer] { steps.answer(answer, context(), unix_ms(), settings_access()); }));
        }
        page.items.push_back(action("Skip this step", "Saves \"skipped\" and shows the next step.",
            [] { steps.answer("skipped", context(), unix_ms(), settings_access()); }));
    } else {
        page.items.push_back(paragraph("Plan finished. Your answers are saved for Claude in wuwa-steps / results.jsonl."));
        page.items.push_back(action("Restart plan", "Starts again from step 1.", [] { steps.restart(unix_ms(), settings_access()); }));
    }
    page.items.push_back(action("Mark this moment", "Saves the time and current settings, so the moment is easy to find later.",
        [] { steps.mark(context(), unix_ms()); }));
    page.items.push_back(setting_toggle("Step card below you",
        "Shows the current step where the controls card usually is. Off shows the controls card, as a public release "
        "does; the plan stays loaded here.", "WuWaSteps_ShowCard"));
    page.items.push_back(record_toggle());
    page.items.push_back(live_text([] { return recorder_line(); }));
    page.items.push_back(live_text([] { return steps.error().empty() ? std::string{} : "plan.json was not read: " + steps.error(); }));
    return page;
}

// The Record page's microphone list: the launcher's microphones and the saved choice (a choice not plugged in
// has its own row until another is chosen).
std::string microphones_key() {
    std::string key{", microphones"};
    for (const auto& mic : VR::get()->get_wuwa_controls().menu_microphones()) key += " " + mic.id + "=" + mic.name;
    if (auto* saved = typed<std::string>("WuWaRecording_Microphone")) key += ", chosen " + saved->value();
    return key;
}

// Pages follow the plan and the camera mode. After a rebuild the same page,
// and the same row when it still exists, stay selected.
std::string layout_key() {
    // The language picker lists names drawn for the current language.
    return (steps.loaded() ? "plan " + std::to_string(steps.revision()) : std::string{"no plan"}) + ", camera " +
        std::to_string(camera_mode()) + (camera_mode() == 2 ? ", flying " + std::to_string(free_style()) : std::string{}) +
        ", language " + wuwa_l10n::language() + microphones_key() + ", shortcuts " + std::to_string(wuwa_shortcut_keys::revision()) +
        (wuwa_lgui_viewport::installed() ? (VR::get()->is_wuwa_ui_window_size_enabled() ? ", window-size UI" : ", tall UI") : "");
}

void refresh_pages() {
    const auto key = layout_key();
    if (!pages.empty() && key == built_key) return;
    const bool want_test = steps.loaded();
    std::string page_title{"Home"}, focus_label, focus_key;
    if (!pages.empty()) {
        const auto& old = pages[std::clamp(state.page, 0, static_cast<int>(pages.size()) - 1)];
        page_title = old.title;
        if (state.focus >= 0 && state.focus < static_cast<int>(old.items.size())) {
            focus_label = old.items[state.focus].label;
            focus_key = old.items[state.focus].key;
        }
    }
    pages.clear();
    pages.push_back(home_page());
    if (want_test) pages.push_back(test_page());
    const auto help_at = pages.size();
    rows.clear();
    pages.push_back(view_page());
    pages.push_back(camera_page());
    pages.push_back(hud_page());
    pages.push_back(controls_page());
    pages.push_back(record_page());
    for (const bool keyboard : {false, true}) pages.push_back(shortcuts_page(keyboard));
    // The Help pages show rows of the others, so they are made last; Help itself comes right after Home.
    pages.insert(pages.begin() + static_cast<std::ptrdiff_t>(help_at), help_page());
    for (const auto& problem : problems()) pages.push_back(problem_page(problem));
    pages.push_back(changed_page());
    int index = 0;
    for (int i = 0; i < static_cast<int>(pages.size()); ++i) {
        if (pages[i].title == page_title) index = i;
    }
    if (want_test && !built_with_test) index = 1; // a new plan opens on its Test page
    const auto scroll = state.scroll;
    set_page(pages, state, index);
    if (!focus_label.empty() && pages[index].title == page_title) {
        const auto& items = pages[index].items;
        // Two rows of What I changed can have the same name: a shortcut on the controller and on the keyboard.
        const auto same = [&](bool key) {
            return std::find_if(items.begin(), items.end(), [&](const Item& item) {
                return item.label == focus_label && (!key || item.key == focus_key) && focusable(item); });
        };
        auto found = same(true);
        if (found == items.end()) found = same(false);
        if (found != items.end()) {
            state.focus = static_cast<int>(found - items.begin());
            state.scroll = scroll;
        }
    }
    built_with_test = want_test;
    built_key = key;
}

// Soft-edged across its width, so the thin beam quad has no hard sides.
// Premultiplied, like everything ImGui draws into the cleared UI image.
void draw_beam_swatch(ImDrawList* list) {
    if (!list) return;
    const float w = static_cast<float>(beam_swatch_width), h = static_cast<float>(beam_swatch_rows);
    const ImU32 edge = IM_COL32(255, 236, 190, 0), core = IM_COL32(255, 236, 190, 235);
    list->AddRectFilledMultiColor(ImVec2{0.0f, 0.0f}, ImVec2{w * 0.5f, h}, edge, core, core, edge);
    list->AddRectFilledMultiColor(ImVec2{w * 0.5f, 0.0f}, ImVec2{w, h}, core, edge, edge, core);
}

Moves read_moves() {
    const auto& io = ImGui::GetIO();
    const auto down = [](ImGuiKey key) { return ImGui::IsKeyDown(key); };
    const auto analog = [](ImGuiKey key) { return ImGui::GetKeyData(key)->AnalogValue; };
    const auto once = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, false); };
    // Either stick steers; whichever is pushed further counts, one direction at a time.
    float x = analog(ImGuiKey_GamepadLStickRight) - analog(ImGuiKey_GamepadLStickLeft);
    float y = analog(ImGuiKey_GamepadLStickUp) - analog(ImGuiKey_GamepadLStickDown);
    const auto consider = [&](float cx, float cy) {
        if (cx * cx + cy * cy > x * x + y * y) { x = cx; y = cy; }
    };
    consider(analog(ImGuiKey_GamepadRStickRight) - analog(ImGuiKey_GamepadRStickLeft),
        analog(ImGuiKey_GamepadRStickUp) - analog(ImGuiKey_GamepadRStickDown));
    VR::MenuPad pad{};
    const bool direct = VR::get()->menu_controller_pad(pad);
    if (direct) {
        consider(pad.lx, pad.ly);
        consider(pad.rx, pad.ry);
    }
    const auto dir = stick.read(x, y);
    const auto press = [](bool now, bool& was) { const bool pressed = now && !was; was = now; return pressed; };
    // Turning VR controllers on or off changes how their buttons get here, and the press that did it is still held: it
    // must not count again on the other way in. All pad buttons wait until they are let go.
    static bool was_direct{}, held_over{};
    static double switched{};
    if (std::exchange(was_direct, direct) != direct) { held_over = true; switched = seconds(); }
    if (held_over && seconds() - switched > 0.25 && !pad.accept && !pad.back && !pad.prev_page && !pad.next_page && !down(ImGuiKey_GamepadFaceDown) &&
        !down(ImGuiKey_GamepadFaceRight) && !down(ImGuiKey_GamepadFaceLeft) && !down(ImGuiKey_GamepadL1) && !down(ImGuiKey_GamepadR1)) held_over = false;
    if (held_over) pad_was.accept = pad_was.back = pad_was.prev_page = pad_was.next_page = true;
    const auto once_pad = [&](ImGuiKey key) { return !held_over && once(key); };
    const bool pad_accept = press(direct && pad.accept, pad_was.accept);
    const bool pad_back = press(direct && pad.back, pad_was.back);
    const bool pad_prev = press(direct && pad.prev_page, pad_was.prev_page);
    const bool pad_next = press(direct && pad.next_page, pad_was.next_page);
    if (pad_accept || pad_back || pad_prev || pad_next) wuwa_input_activity::note_vr(GetTickCount64());
    Held held;
    held.up = down(ImGuiKey_GamepadDpadUp) || down(ImGuiKey_UpArrow) || dir == Dir::Up;
    held.down = down(ImGuiKey_GamepadDpadDown) || down(ImGuiKey_DownArrow) || dir == Dir::Down;
    held.left = down(ImGuiKey_GamepadDpadLeft) || down(ImGuiKey_LeftArrow) || dir == Dir::Left;
    held.right = down(ImGuiKey_GamepadDpadRight) || down(ImGuiKey_RightArrow) || dir == Dir::Right;
    const bool accept = once_pad(ImGuiKey_GamepadFaceDown) || once(ImGuiKey_Enter) || once(ImGuiKey_KeypadEnter) ||
        once(ImGuiKey_Space) || pad_accept;
    // On a page opened from another one, Backspace goes back as it does everywhere else; it must not reset a setting there.
    const bool opened = state.page >= 0 && state.page < static_cast<int>(pages.size()) && !pages[state.page].parent.empty();
    const bool backspace = once(ImGuiKey_Backspace);
    const bool back = once_pad(ImGuiKey_GamepadFaceRight) || once(ImGuiKey_Escape) || pad_back || (backspace && opened);
    const bool prev_page = once_pad(ImGuiKey_GamepadL1) || (once(ImGuiKey_Tab) && io.KeyShift) || pad_prev;
    const bool next_page = once_pad(ImGuiKey_GamepadR1) || (once(ImGuiKey_Tab) && !io.KeyShift) || pad_next;
    const bool reset = once_pad(ImGuiKey_GamepadFaceLeft) || once(ImGuiKey_Delete) || (backspace && !opened);
    // On a shortcut's row a letter or digit is its new key, whatever that key does elsewhere in this menu.
    const Item* row = state.page >= 0 && state.page < static_cast<int>(pages.size()) && state.focus >= 0 &&
        state.focus < static_cast<int>(pages[state.page].items.size()) ? &pages[state.page].items[state.focus] : nullptr;
    const bool takes_keys = row && row->by_key && focusable(*row) && (state.source == Source::Buttons || state.lit == state.focus);
    // Another row or page: what is chosen there is a choice of its own (WuWaShortcutKeys.hpp, Swapper).
    static std::string chosen_row;
    if (auto now = row ? pages[state.page].title + "/" + row->key + row->label : std::string{}; now != chosen_row) {
        chosen_row = std::move(now);
        wuwa_shortcut_keys::end_choice();
    }
    if (takes_keys && !io.KeyCtrl && !io.KeyAlt) {
        for (const char c : wuwa_shortcut_keys::keys)
            if (once(static_cast<ImGuiKey>(c <= '9' ? ImGuiKey_0 + (c - '0') : ImGuiKey_A + (c - 'A')))) { row->by_key(c); break; }
    }
    const bool full_text = once(ImGuiKey_GamepadBack) || (!takes_keys && once(ImGuiKey_I));
    if (once(ImGuiKey_GamepadFaceUp) || (!takes_keys && once(ImGuiKey_M))) start_moving_menu();
    // A gamepad or the keyboard ends the laser at once (otherwise it waits for a
    // controller that was put down or switched off to go quiet).
    const bool used = held.up || held.down || held.left || held.right || accept || back || prev_page || next_page;
    if (used && !pad_accept && !pad_back && !pad_prev && !pad_next && VR::get()->menu_pointer_active()) {
        VR::get()->menu_pointer_yield();
    }
    auto moves = mover.read(held, accept, back, prev_page, next_page, seconds());
    moves.reset = reset;
    moves.full_text = full_text;
    return moves;
}

// Move menu: sticks, D-pad, arrow keys or WASD turn the menu around you (a
// controller's laser aim does it in the overlay instead); the right stick, a VR
// thumbstick or Page Up / Down changes the distance. A, B, Y, Enter, Escape,
// Space, M, a controller's A / B or a click puts it down.
void move_menu() {
    const auto analog = [](ImGuiKey key) { return ImGui::GetKeyData(key)->AnalogValue; };
    const auto down = [](ImGuiKey key) { return ImGui::IsKeyDown(key); };
    const auto once = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, false); };
    float x = analog(ImGuiKey_GamepadLStickRight) - analog(ImGuiKey_GamepadLStickLeft);
    float y = analog(ImGuiKey_GamepadLStickUp) - analog(ImGuiKey_GamepadLStickDown);
    float z = analog(ImGuiKey_GamepadRStickUp) - analog(ImGuiKey_GamepadRStickDown);
    if (down(ImGuiKey_GamepadDpadRight) || down(ImGuiKey_RightArrow) || down(ImGuiKey_D)) x += 1.0f;
    if (down(ImGuiKey_GamepadDpadLeft) || down(ImGuiKey_LeftArrow) || down(ImGuiKey_A)) x -= 1.0f;
    if (down(ImGuiKey_GamepadDpadUp) || down(ImGuiKey_UpArrow) || down(ImGuiKey_W)) y += 1.0f;
    if (down(ImGuiKey_GamepadDpadDown) || down(ImGuiKey_DownArrow) || down(ImGuiKey_S)) y -= 1.0f;
    if (down(ImGuiKey_PageUp)) z += 1.0f;
    if (down(ImGuiKey_PageDown)) z -= 1.0f;
    VR::MenuPad pad{};
    const bool direct = VR::get()->menu_controller_pad(pad);
    if (direct) { x += pad.lx; y += pad.ly; z += pad.ry; }
    // The VR thumbsticks set the distance even while the game (VR controllers
    // mode) or UEVR's motion controls own them; the stronger push counts once.
    glm::vec2 left{}, right{};
    if (!direct && VR::get()->menu_sticks(left, right)) {
        const float stick = std::abs(right.y) >= std::abs(left.y) ? right.y : left.y;
        if (std::abs(stick) > std::abs(z)) z = stick;
    }
    const auto press = [](bool now, bool& was) { const bool pressed = now && !was; was = now; return pressed; };
    const bool pad_done = press(direct && pad.accept, move_was.accept) | press(direct && pad.back, move_was.back);
    const double now = seconds();
    const float dt = move_last > 0.0 ? static_cast<float>(std::clamp(now - move_last, 0.0, 0.1)) : 0.0f;
    move_last = now;
    const auto dead = [](float v) { return std::abs(v) < 0.2f ? 0.0f : std::clamp(v, -1.0f, 1.0f); };
    if (!VR::get()->menu_pointer_active()) {
        if (auto* yaw = typed<float>(menu_yaw_key())) yaw->value() = std::clamp(yaw->value() + dead(x) * 60.0f * dt, -150.0f, 150.0f);
        if (auto* pitch = typed<float>(menu_pitch_key())) pitch->value() = std::clamp(pitch->value() + dead(y) * 40.0f * dt, -60.0f, 60.0f);
    }
    if (auto* distance = typed<float>("UI_Framework_Distance")) distance->value() = std::clamp(distance->value() + dead(z) * 0.8f * dt, 0.8f, 4.0f);
    if (once(ImGuiKey_GamepadFaceDown) || once(ImGuiKey_GamepadFaceRight) || once(ImGuiKey_GamepadFaceUp) ||
        once(ImGuiKey_Enter) || once(ImGuiKey_KeypadEnter) || once(ImGuiKey_Escape) || once(ImGuiKey_Space) ||
        once(ImGuiKey_M) || pad_done) {
        moving_menu.store(false, std::memory_order_relaxed);
    }
}
}

void tick() {
    if (!wuwa_test::is_wuwa()) return;
    steps.poll(Framework::get_persistent_dir() / "wuwa-steps", unix_ms(), settings_access());
    update_recording();
}

// A finished plan, or the card switched off, gives the place back to the controls card.
bool overlay_wanted() {
    if (!wuwa_test::is_wuwa() || !steps.loaded() || steps.finished()) return false;
    auto* card = typed<bool>("WuWaSteps_ShowCard");
    return !card || card->value();
}

bool showing() {
    return GetTickCount64() < showing_until.load(std::memory_order_relaxed);
}

bool moving() {
    return moving_menu.load(std::memory_order_relaxed) && showing();
}

float height_share(float aspect) {
    const float fraction = std::clamp(VR::get()->vr_menu_size(), 0.4f, 1.0f);
    return (std::min)(aspect * 780.0f / 1200.0f, 1.0f) * fraction;
}

bool draw(const ImVec2& target_size) {
    if (!wuwa_test::is_wuwa()) return false;
    tick();
    // Emergency keys (window thread): 1 = this menu (turned back on), 2 = the classic window.
    if (const auto request = open_request.exchange(0, std::memory_order_acq_rel); request == 2) {
        classic = true;
    } else if (request == 1) {
        if (auto* enabled = typed<bool>("VR_WuWaVrMenu")) enabled->value() = true;
        classic = false;
    }
    if (classic) return false;
    auto* enabled = typed<bool>("VR_WuWaVrMenu");
    if (enabled && !enabled->value()) return false;
    showing_until.store(GetTickCount64() + 250, std::memory_order_relaxed);
    refresh_pages();

    // 1200 x 780 design, scaled to the chosen share of the UI target.
    const float fraction = std::clamp(VR::get()->vr_menu_size(), 0.4f, 1.0f);
    const float width = (std::min)(target_size.x, target_size.y * 1200.0f / 780.0f) * fraction;
    const ImVec2 size{width, width * 780.0f / 1200.0f};
    const ImVec2 pos{(target_size.x - size.x) * 0.5f, (target_size.y - size.y) * 0.5f};
    ImGui::SetNextWindowPos(ImVec2{0.0f, 0.0f});
    ImGui::SetNextWindowSize(target_size);
    ImGui::Begin("WuWa VR menu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse |
        ImGuiWindowFlags_NoBringToFrontOnFocus);
    Look look{1.0f, wuwa_l10n::sheet_font()};
    look.device = static_cast<wuwa_pad3d::Device>(wuwa_input_activity::last_device());
    look.time = ImGui::GetTime();
    if (rec_since >= 0.0) look.badge = "REC " + rec_clock();
    else if (wuwa_config_save::paused.load()) look.badge = wuwa_l10n::text("NOT SAVING");
    // Move menu: a click (the laser's trigger or the mouse) puts the menu down
    // and is kept from the rows under it until the button is released.
    auto& io = ImGui::GetIO();
    if (moving_menu.load(std::memory_order_relaxed) && io.MouseClicked[0]) {
        moving_menu.store(false, std::memory_order_relaxed);
        swallow_click = true;
    }
    if (swallow_click) {
        if (!io.MouseDown[0]) swallow_click = false;
        io.MouseDown[0] = false; io.MouseClicked[0] = false; io.MouseReleased[0] = false;
    }
    // The right mouse button drags the menu around you at any time.
    if (!moving_menu.load(std::memory_order_relaxed) && io.MouseDown[1] && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
        leave_screen_low();
        if (auto* yaw = typed<float>(menu_yaw_key())) yaw->value() = std::clamp(yaw->value() + io.MouseDelta.x * 0.1f, -150.0f, 150.0f);
        if (auto* pitch = typed<float>(menu_pitch_key())) pitch->value() = std::clamp(pitch->value() - io.MouseDelta.y * 0.1f, -60.0f, 60.0f);
    }
    Moves moves{};
    if (moving_menu.load(std::memory_order_relaxed)) move_menu(); else moves = read_moves();
    if (setup_active) {
        wuwa_menu::draw_setup(setup, moves, pos, size, look);
        if (setup.result != SetupResult::Open) finish_setup();
    } else {
        wuwa_menu::draw(pages, state, moves, pos, size, look);
    }
    if (moving_menu.load(std::memory_order_relaxed)) {
        const auto shown = wuwa_l10n::text(VR::get()->menu_pointer_active() ?
            N_("Moving the menu: point where you want it, thumbstick up / down for distance, then pull the trigger.") :
            N_("Moving the menu: stick, D-pad or arrow keys. Right stick or Page Up / Down: distance. A or Enter: put it down."));
        const char* text = shown.c_str();
        auto* list = ImGui::GetForegroundDrawList();
        ImFont* font = wuwa_l10n::sheet_font() ? wuwa_l10n::sheet_font() : ImGui::GetFont();
        const float font_size = size.y * 0.04f;
        const ImVec2 text_size = font->CalcTextSizeA(font_size, size.x, 0.0f, text);
        const ImVec2 at{pos.x + (size.x - text_size.x) * 0.5f, pos.y - text_size.y - font_size * 0.6f};
        list->AddRectFilled(ImVec2{at.x - font_size * 0.5f, at.y - font_size * 0.3f},
            ImVec2{at.x + text_size.x + font_size * 0.5f, at.y + text_size.y + font_size * 0.3f}, IM_COL32(20, 18, 14, 230), font_size * 0.4f);
        list->AddText(font, font_size, at, IM_COL32(255, 236, 190, 255), text);
    }
    ImGui::End();
    draw_beam_swatch(ImGui::GetForegroundDrawList());
    if (state.close_requested) {
        state.close_requested = false;
        g_framework->set_draw_ui(false);
    }
    return true;
}

// Always in the classic window, also after "Use this menu when opening UEVR" was turned off
// (the window then showed no way back, even after a restart); it turns that setting on again.
void draw_back_button() {
    if (!wuwa_test::is_wuwa()) return;
    if (ImGui::Button(wuwa_l10n::label("Back to the WuWa VR menu").c_str())) {
        if (auto* enabled = typed<bool>("VR_WuWaVrMenu")) enabled->value() = true;
        classic = false;
    }
}

void request_open(bool classic_window) {
    open_request.store(classic_window ? 2 : 1, std::memory_order_release);
}

bool setup_pending() {
    if (!wuwa_test::is_wuwa()) return false;
    auto* enabled = typed<bool>("VR_WuWaVrMenu");
    auto* done = typed<int32_t>("WuWaSetup_Version");
    return enabled && enabled->value() && done && done->value() < setup_version;
}

void start_setup() {
    start_setup_run(true);
}

void on_closed() {
    // Closed half way (L3 + R3, the emergency keys): not answered, so the first-launch setup comes back next launch.
    setup_active = false;
    classic = false;
    more_open.clear(); // More settings closes with the menu
    state.full_text = false;
    go_back(pages, state); // the next opening starts on a page of the rail
    state.focus = -1;
    wuwa_shortcut_keys::end_choice();
    state.dragging = -1;
    state.close_requested = false;
    pad_was = {};
    stick.held = Dir::None;
    moving_menu.store(false, std::memory_order_relaxed);
    swallow_click = false;
    showing_until.store(0, std::memory_order_relaxed);
}

void draw_step_overlay(ImDrawList* list, const ImVec2& size) {
    const auto* plan = steps.plan();
    if (!plan || !list) return;
    ImFont* font = wuwa_l10n::sheet_font() ? wuwa_l10n::sheet_font() : ImGui::GetFont();
    wuwa_menu::draw_step_card(list, size, font, *plan, steps.index(), rec_since >= 0.0 ? rec_clock() : std::string{}, steps.error());
}

bool hint_active() {
    if (!wuwa_test::is_wuwa()) return false;
    auto* vr = VR::get().get();
    const auto now = GetTickCount64();
    const auto seen = wuwa_cinematic_framing::constrained_ms.load(std::memory_order_relaxed);
    const bool cinematic = seen != 0 && now >= seen && now - seen < 500;
    const bool full_vr = vr->is_hmd_active() && !g_framework->is_drawing_ui() &&
        !vr->is_using_2d_screen() && !vr->is_using_mono_theatre();
    const bool eligible = vr->is_cinema_hint_enabled() && full_vr;
    const auto near_at = wuwa_near_clip::near_seen_ms.load(std::memory_order_relaxed);
    const bool near_recent = near_at != 0 && now >= near_at && now - near_at < 600;
    auto* note = typed<bool>("WuWaControls_NearHint");
    auto* hiding = typed<bool>("WuWaControls_HideNearCharacters");
    const bool near_eligible = full_vr && note && note->value() && hiding && !hiding->value();
    // The camera script reports a nudge value in story shots it can nudge (game camera, full VR). It also counts
    // a close-up lens without the plot, which the login screen has (test 18c), so the note asks for the plot too.
    const auto nudge_now = vr->get_wuwa_controls().story_nudge_now();
    const bool story_shot = !nudge_now.empty() && vr->get_wuwa_controls().plot_running();
    auto* story_note = typed<bool>("WuWaControls_StoryNudgeHint");
    auto* nudge = typed<bool>("WuWaControls_StoryNudge");
    const bool story_eligible = full_vr && story_note && story_note->value() && nudge && nudge->value();
    const bool nudged = !nudge_now.empty() && std::abs(std::atof(nudge_now.c_str())) >= 1.0;
    static bool rec_was_live{};
    const auto rec_now = vr->get_wuwa_controls().menu_recording_state();
    const bool rec_live = rec_now == "starting" || rec_now == "recording" || rec_now == "finishing";
    if (rec_now != "waiting") {
        if (rec_was_live && !rec_live) {
            const auto asked = vr->get_wuwa_controls().recording_stop_requested_ms();
            if (asked == 0 || now < asked || now - asked > 30000) {
                std::scoped_lock lock{hint_mutex};
                rec_note = rec_now == "error" ? 2 : rec_now == "offline" ? 3 : 1;
                rec_note_until = now + 8000;
            }
        }
        rec_was_live = rec_live;
    }
    static bool id_told{};
    if (!rec_live) id_told = false;
    const bool tell_id = rec_live && !id_told && vr->get_wuwa_controls().player_id_unconfirmed();
    std::scoped_lock lock{hint_mutex};
    if (tell_id) {
        id_told = true;
        id_note_until = now + 10000;
    }
    const bool id_on = now < id_note_until;
    const bool rec_on = now < rec_note_until;
    const bool cinema_on = hint.update(cinematic, eligible, now);
    // One note at a time: the scene note first; this one waits rather than running unseen.
    const bool near_on = !cinema_on && near_hint.update(near_recent, near_eligible, now);
    // Switched back on (the menu, or a steps plan): a fresh start, shown in the next story scene again (test 18c:
    // re-enabled, it never came back, the old scene's note counting as shown).
    static bool story_note_was_on{};
    const bool story_note_on = story_note && story_note->value();
    if (story_note_on && !story_note_was_on) story_hint = CinemaHint{1500, 6000, 120000};
    story_note_was_on = story_note_on;
    const bool story_on = !cinema_on && !near_on && story_hint.update(story_shot, story_eligible, now);
    // The nudge note: 3 notes, or using the nudge, turns it off; it ends a note it is showing first. Using means
    // moving it from the game's spot while the note is on, not a nudge kept from before.
    static bool was_nudged{};
    const bool used = nudged && !was_nudged;
    was_nudged = nudged;
    static bool story_used{};
    if (!story_note_on) story_used = false; else if (used) story_used = true;
    if (auto* shown = typed<int32_t>("WuWaControls_StoryNudgeHintShown")) {
        static std::uint64_t story_counted{};
        if (story_on && story_hint.shown != story_counted) {
            story_counted = story_hint.shown;
            shown->value() = (std::max)(shown->value(), 0) + 1;
            g_framework->deferred_save_config();
        }
        if (!story_on && story_note_on && (shown->value() >= story_note_count || story_used)) {
            story_note->value() = false;
            shown->value() = 0;
            g_framework->deferred_save_config();
        }
    }
    // Shown near_note_count times, then it turns itself off, as the view hints do (owner, 15 Oct:
    // useful at first, then in the way). Counted when a note starts; switched off when the last
    // one ends (switching off at once would cut that note short).
    static std::uint64_t counted{};
    static bool was_near{};
    if (auto* shown = typed<int32_t>("WuWaControls_NearHintShown")) {
        if (near_on && near_hint.shown != counted) {
            counted = near_hint.shown;
            shown->value() = (std::max)(shown->value(), 0) + 1;
            g_framework->deferred_save_config();
        }
        if (was_near && !near_on && shown->value() >= near_note_count && note) {
            note->value() = false;
            shown->value() = 0;
            g_framework->deferred_save_config();
        }
    }
    was_near = near_on;
    hint_kind = rec_on ? 4 : id_on ? 6 : cinema_on ? 1 : near_on ? 2 : story_on ? 3 : 0;
    return hint_kind != 0;
}

bool dialogue_note_showing() {
    std::scoped_lock lock{hint_mutex};
    return hint_kind == 2 || hint_kind == 3;
}

void draw_hint(ImDrawList* list, const ImVec2& size) {
    ImFont* font = wuwa_l10n::sheet_font() ? wuwa_l10n::sheet_font() : ImGui::GetFont();
    int kind{};
    {
        std::scoped_lock lock{hint_mutex};
        kind = hint_kind;
    }
    if (kind == 4) {
        int which{};
        {
            std::scoped_lock lock{hint_mutex};
            which = rec_note;
        }
        if (which == 2) {
            wuwa_menu::draw_note(list, size, font, "Recording stopped",
                "It ended with an error; the WuWa VR app says why. Parts already saved are kept.",
                "You did not stop it, so this note tells you.", true);
        } else if (which == 3) {
            wuwa_menu::draw_note(list, size, font, "Recording stopped",
                "The WuWa VR app closed, which ends the recording. Parts already saved are kept.",
                "You did not stop it, so this note tells you.", true);
        } else {
            wuwa_menu::draw_note(list, size, font, "Recording stopped",
                "It is saved. Start a new one on the WuWa VR menu's Record page.",
                "You did not stop it, so this note tells you.", true);
        }
        return;
    }
    if (kind == 6) {
        wuwa_menu::draw_note(list, size, font, "Your player ID may be in this video",
            "WuWa VR could not hide it in the game. Watch the video before you share it.",
            "This can happen after a game update.", true);
        return;
    }
    if (kind == 2) {
        // Short and high: it shows during dialogue (test 16: the full note was in the way; 17p:
        // the overlay lifts it above the HUD, OverlayComponent).
        wuwa_menu::draw_note(list, size, font, "Hide characters at your eyes", "LT + RT, then Y",
            "Shows 3 times, then turns itself off (Camera page).", true);
        return;
    }
    if (kind == 3) {
        // The same short, high note: it shows during dialogue too.
        wuwa_menu::draw_note(list, size, font, "Story camera nudge", "Hold L3, then Y: nearer, X: back, Y + X: reset",
            "Shows 3 times, then turns itself off (Camera page).", true);
        return;
    }
    wuwa_menu::draw_note(list, size, font, "Cinematic scene",
        "Looks wrong? Hold LT + RT, then click R3 for the stereo screen (hold R3: mono).",
        "Turn this note off in the menu, Views page.");
}
}
