#pragma once

#include <chrono>
#include <atomic>
#include <array>
#include <mutex>
#include <nlohmann/json_fwd.hpp>
#include "Mod.hpp"
#include "utility/WuWaMouseRearm.hpp"
#include "utility/WuWaMotionTrace.hpp"
#include "utility/WuWaControlRecovery.hpp"
#include "utility/WuWaShippedDefaults.hpp"
#include "utility/WuWaPrivacy.hpp"
#include "utility/WuWaVideoBridge.hpp"
#include "utility/WuWaMenuSignals.hpp"
#include "utility/WuWaPosePair.hpp"
#include "utility/WuWaAutoCinema.hpp"
#include "utility/WuWaNearClip.hpp"
#include "utility/WuWaPlayStationHid.hpp"
#include "utility/WuWaShortcutSheet.hpp"
#include "utility/WuWaShortcutKeys.hpp"
#include "utility/WuWaCursorClip.hpp"
#include "utility/WuWaKeyboard.hpp"

namespace vrmod {

// Native presentation/input bridge for the frame-driven Polar control script.
// It never obtains Unreal objects from an XInput callback.
class WuWaControlsComponent : public ModComponent {
public:
    bool sync_eye_lod() const { return m_sync_eye_lod->value(); }
    bool sync_eye_shadows() const { return m_sync_eye_shadows->value(); }
    bool stereo_dof() const { return m_stereo_dof->value(); }
    int stereo_dof_source() const { return m_stereo_dof_source->value(); }
    bool stereo_all_effects() const { return m_stereo_effects->value() == 1; }
    bool refill_far_lighting() const { return m_refill_far_lighting->value(); }
    bool ambient_occlusion() const { return m_ambient_occlusion->value(); }
    // Whether AO actually renders (r.AmbientOcclusionLevels non-zero), however it was turned on:
    // the toggle, or a value set in UEVR's cvar list. Written by CVarManager on the game thread.
    bool ambient_occlusion_rendering() const { return m_ao_rendering.load(std::memory_order_relaxed); }
    void set_ambient_occlusion_rendering(bool on) { m_ao_rendering.store(on, std::memory_order_relaxed); }
    bool automatic_runs() const { return m_run_auto->value(); }
    // One line about the treadmill run: on, last one, or how one starts (translated, logical order).
    std::string run_status() const;
    bool suppress_npc_rim() const { return m_suppress_npc_rim.requested.load(); }
    bool full_terrain_detail() const { return m_terrain_detail->value(); }
    bool flat_detail_distance() const { return m_flat_detail_distance->value(); }
    bool steady_objects() const { return m_steady_objects->value(); }
    bool steady_desktop_view() const { return m_steady_desktop->value(); }
    float steady_desktop_seconds() const { return m_steady_desktop_seconds->value(); }
    bool desktop_hud_as_headset() const { return m_desktop_hud->value() == 0; }
    WuWaControlsComponent();
    ~WuWaControlsComponent() override;
    std::string_view get_name() const override { return "WuWaControls"; }
    void on_draw_ui() override;
    void on_config_load(const utility::Config& cfg, bool set_defaults) override;
    void on_config_save(utility::Config& cfg) override;
    void on_draw_first_person();
    void on_draw_language();
    void on_draw_recovery();
    void on_draw_shortcuts();
    void on_draw_recording();
    void on_draw_experiments();
    void on_frame() override;
    void receive(std::string_view data);
    void record_rendered_view(int32_t index, const Rotator<float>* rotation, const Vector3f* position, bool doubles);
    uint64_t pose_recording_session(std::string* recording_id = nullptr) noexcept;
    static wuwa_pose_pair::Pose sample_recorded_pose(const Rotator<float>* rotation, const Vector3f* position, bool doubles) noexcept;
    void record_pose_pair(const wuwa_pose_pair::Pair& pair) noexcept;
    nlohmann::json diagnostic_status();
    // Lists the game's player ID texts for wuwa_uid_hide.lua (game thread, before each picture is drawn).
    void find_player_ids();
    // Playing with "Hide player IDs" on, and for five seconds nothing confirmed that the ID is hidden.
    bool player_id_unconfirmed() const;
    bool floor_visible() const;
    // For the VR menu's Test page (UI thread): the launcher recorder's state
    // ("offline", "unavailable", "waiting" or its own state), and start / stop
    // with the saved recording settings.
    std::string menu_recording_state();
    void menu_recording_toggle();
    // First person is placing the camera now (any thread; the camera script reports it).
    bool first_person_camera() const { return m_first_person_camera.on.load(std::memory_order_relaxed); }
    // The microphones the launcher lists, for the Record page's choice (UI thread).
    const wuwa_shipped::Values& shipped_settings() const { return m_shipped; }
    std::vector<wuwa_video::Microphone> menu_microphones() const { return m_video.microphones(); }
    // When the menu last asked the recorder to stop (GetTickCount64 ms, 0 never): a recording that ends
    // otherwise gets a note in the headset.
    uint64_t recording_stop_requested_ms() const { return m_recording_stop_asked.load(std::memory_order_relaxed); }
    bool recording_live() const { return m_recording_live.load(std::memory_order_relaxed); }
    bool menu_warning_active() const;
    bool fresh_menu_cursor() const;
    bool menu_warning_visible() const;
    bool mode_warning_active() const;
    bool status_warning_visible() const;
    // The game's mouse cursor drawn over its UI in the headset (the system cursor never reaches it).
    bool cursor_visible() const;
    bool mouse_in_use() const; // a game menu's cursor, moved in the last 10 s, over the game window in front
    bool passive_overlay_visible() const { return status_warning_visible() || floor_visible() || cursor_visible(); }
    void draw_passive_overlay();
    Matrix4x4f floor_transform() const;
    float floor_width() const;
    static bool game_focused(); // The game is the window in front: needed for keys and the mouse.
    static bool pad_focused();  // The pad is the game's: also in the background while the headset shows it.
    bool auto_cinema_active() const;
    wuwa_auto_cinema::Presentation auto_cinema_presentation() const;
    void advance_auto_cinema(bool runtime_ready, bool story_ready, bool character_ready);
    // A story dialogue or video the detector sees (HUD page "Story scenes in 16:9").
    bool story_scene_active() const { return m_story_scene.load(std::memory_order_relaxed); }
    // The detector's plot flag (story dialogue or cutscene running), whatever the view or layout.
    bool plot_running() const { const auto seen = m_plot_seen_ms.load(); return seen && GetTickCount64() - seen < 1500; }
    // This game frame: decoupled pitch gives the game camera's tilt back (story scene or
    // ultimate), and the diorama shows the normal view (ultimate). Both false with the
    // options off or the detector silent.
    bool decoupled_pitch_paused() const { return m_frame_pitch_paused.load(std::memory_order_relaxed); }
    bool diorama_paused() const { return m_frame_diorama_paused.load(std::memory_order_relaxed); }
    // Whether the detector has to watch the camera mode and plot for the two pauses above.
    bool wants_camera_detect() const;
    void request_level_camera() { m_level_status.set(""); m_level_request.set("true"); }
    std::string level_status() const;
    // The camera at the character screen's showroom (HUD page "Character screen in the taller layout").
    bool character_screen_active() const { return m_character_screen.load(std::memory_order_relaxed); }
    // The story camera nudge the camera script applies now, in cm ("+4"), or empty outside story shots.
    std::string story_nudge_now() const { return m_story_nudge_now.get(); }
    // Back to the game's spot, as L3 + Y + X does (the VR menu's reset): the keys value reads "reset" briefly.
    void reset_story_nudge() { m_story_reset_ms.store(GetTickCount64()); }
    std::string auto_cinema_status() const;
    void reset_auto_cinema();
    void override_auto_cinema();
    // Keyboard and mouse shortcuts (utility/WuWaKeyboard.hpp): Framework::on_message passes every
    // game-window message here first; true keeps it from the game (and from UEVR's own handling).
    bool on_keyboard_message(UINT message, WPARAM w_param, LPARAM l_param);
    // Recenter as L3 + A does: view, horizon and portal, and the seated position when that option is on.
    void recenter_like_shortcut() { recenter(m_recenter_position->value()); }
    // HUD / mouse mode (L3 + LB), for the VR menu.
    bool adjustment_on() const { return m_adjust.get() == "true"; }
    void set_adjustment(bool on);
    // The keyboard and mouse were used more recently than a controller: cards and hints name keys.
    bool keyboard_in_use() const;
    // The VR key's name on this keyboard layout ("`" on US / UK), for cards and notices; empty when off.
    std::string vr_key_name() const;

private:
    std::unique_ptr<wuwa_ps_hid::Reader> m_playstation{std::make_unique<wuwa_ps_hid::Reader>()};
    wuwa_ps::MenuGesture m_playstation_menu;
    uint64_t m_playstation_generation{};
    void advance_playstation();
    struct PlayStationValue : ModString {
        WuWaControlsComponent& owner;
        bool status;
        PlayStationValue(WuWaControlsComponent& o, const char* name, bool s)
            : ModString{name, ""}, owner{o}, status{s} {}
        std::string get() const override;
        void set(const std::string&) override {}
        void config_load(const utility::Config&, bool) override {}
        void config_save(utility::Config&) override {}
    } m_playstation_state{*this, "WuWaControls_PlayStationState", false},
      m_playstation_status{*this, "WuWaControls_PlayStationStatus", true};
    mutable std::mutex m_cinema_mutex;
    wuwa_auto_cinema::Lease m_cinema_lease;
    std::atomic<wuwa_auto_cinema::Presentation> m_cinema_presentation{wuwa_auto_cinema::Presentation::none};
    std::string m_cinema_signal{"Detector has not reported"};
    double m_cinema_detection_ms{};
    // The same detector samples, held with the cinema lease's timing, for the 16:9
    // layout during story scenes. Never changes the view.
    wuwa_auto_cinema::Lease m_story_lease;
    uint64_t m_picture_seen_ms{}; // the last sample with a story picture on screen (cinema mutex)
    std::atomic<bool> m_story_scene{false};
    // And for the taller layout while the character screen is open (test 17g).
    wuwa_auto_cinema::Lease m_showroom_lease;
    std::atomic<bool> m_character_screen{false};
    int8_t m_layout_seen{-1}; // the last full VR layout (game thread), -1 before the first tick
    // Transient protocol: generation fences old Lua callbacks; native expiry
    // restores the base view even if Lua stops running without reset callbacks.
    struct CinemaValue : ModString {
        WuWaControlsComponent& owner;
        int kind;
        CinemaValue(WuWaControlsComponent& owner_, int kind_, const char* name)
            : ModString{name, ""}, owner{owner_}, kind{kind_} {}
        std::string get() const override;
        void set(const std::string&) override;
        void config_load(const utility::Config&, bool) override {}
        void config_save(utility::Config&) override {}
    } m_cinema_producer{*this, 0, "WuWaControls_AutoCinemaProducer"},
      m_cinema_sample{*this, 1, "WuWaControls_AutoCinemaSample"},
      m_cinema_status{*this, 2, "WuWaControls_AutoCinemaStatus"},
      m_effective_mono{*this, 3, "WuWaControls_EffectiveMonoTheatre"},
      m_toggle_mono{*this, 4, "WuWaControls_ToggleMonoTheatre"},
      m_toggle_screen{*this, 5, "WuWaControls_ToggleStereoScreen"},
      m_effective_screen{*this, 6, "WuWaControls_EffectiveScreen"},
      m_scene_detect{*this, 7, "WuWaControls_StoryLayoutDetect"},
      m_character_detect{*this, 8, "WuWaControls_CharacterLayoutDetect"},
      m_camera_detect{*this, 9, "WuWaControls_CameraDetect"};
    struct FocusValue : ModToggle {
        FocusValue() : ModToggle{"WuWaControls_Focused", false} {}
        std::string get() const override { return pad_focused() ? "true" : "false"; }
        void set(const std::string&) override {}
        void config_load(const utility::Config&, bool) override {}
        void config_save(utility::Config&) override {}
    } m_focus;

    struct ClockValue : ModFloat {
        ClockValue() : ModFloat{"WuWaControls_Clock", 0.0f} {}
        std::string get() const override { return std::to_string((double)GetTickCount64() / 1000.0); }
        void set(const std::string&) override {}
        void config_load(const utility::Config&, bool) override {}
        void config_save(utility::Config&) override {}
    } m_clock;
    struct RecordingValue : ModToggle {
        RecordingValue() : ModToggle{"WuWaControls_Recording",false} {}
        std::string get() const override { return wuwa_motion::active() ? "true" : "false"; }
        void set(const std::string&) override {}
        void config_load(const utility::Config&,bool) override {}
        void config_save(utility::Config&) override {}
    } m_recording;

    struct NativeMenuValue : ModToggle {
        NativeMenuValue() : ModToggle{"WuWaControls_NativeMenu", false} {}
        std::string get() const override {
            // Only render observations here. Feeding the Lua cursor report
            // back into this getter would keep a closed menu latched on.
            return wuwa_menu::detected(GetTickCount64(), false) ? "true" : "false";
        }
        void set(const std::string&) override {}
        void config_load(const utility::Config&, bool) override {}
        void config_save(utility::Config&) override {}
    } m_native_menu;

    // Adjustment is a temporary input mode, never restored on the next launch.
    struct AdjustValue : ModToggle {
        AdjustValue() : ModToggle{"WuWaControls_AdjustMode", false} {}
        void config_load(const utility::Config&, bool) override { value()=false; }
        void config_save(utility::Config&) override {}
    } m_adjust;

    // One-shot requests and results cross the UI/game-thread boundary; neither
    // is a player preference or part of profile restoration.
    struct HudAspectRequest : ModToggle {
        HudAspectRequest() : ModToggle{"WuWaControls_ResetHudAspect", false} {}
        std::atomic<bool> pending{false};
        std::string get() const override { return pending.load() ? "true" : "false"; }
        void set(const std::string& text) override { pending.store(text=="true" || text=="1"); }
        void config_load(const utility::Config&, bool) override { pending.store(false); }
        void config_save(utility::Config&) override {}
    } m_hud_aspect_request;
    struct HudAspectStatus : ModString {
        HudAspectStatus() : ModString{"WuWaControls_HudAspectStatus", "Ready"} {}
        mutable std::mutex mutex;
        std::string status{"Ready"};
        std::string get() const override { std::scoped_lock lock{mutex}; return status; }
        void set(const std::string& text) override { std::scoped_lock lock{mutex}; status=text.substr(0,512); }
        void config_load(const utility::Config&, bool) override { set("Ready"); }
        void config_save(utility::Config&) override {}
    } m_hud_aspect_status;
    // Close-up match (02_WuWaVR_PolarControls.lua): how much of a long-lens
    // shot's subject size full VR keeps, in percent; 0 is off. Its live report
    // is transient, like the HUD status above.
    const ModSlider::Ptr m_lens_match{ModSlider::create("WuWaControls_LensMatch", 0.0f, 150.0f, 75.0f)};
    // The closest the eye may come to the subject, in cm.
    const ModSlider::Ptr m_lens_nearest{ModSlider::create("WuWaControls_LensNearest", 5.0f, 150.0f, 10.0f)};
    // Experiment: depth of field in stereo views (the camera script sets the show flag).
    const ModToggle::Ptr m_stereo_dof{ModToggle::create("WuWaStereo_DepthOfField", true)};
    // Which eye's depth of field both eyes use (the second view lacks it), and a
    // blur multiplier the camera script applies to the f-stop in full VR.
    const ModCombo::Ptr m_stereo_dof_source{ModCombo::create("WuWaStereo_DepthOfFieldSource", {"First view", "Second view", "Auto"}, 2)};
    // The second eye is built from a default camera: copy only the blur, or every
    // plain post-process value (grading, vignette, exposure...) as well (test 3g).
    const ModCombo::Ptr m_stereo_effects{ModCombo::create("WuWaStereo_EyeEffects", {"Blur only", "All camera effects"}, 1)};
    // Close-up subject: characters inside the 2D frame (3g) or the game's focus distance (3f).
    const ModCombo::Ptr m_lens_subject{ModCombo::create("WuWaControls_LensSubject", {"Characters in the shot", "Game focus only"}, 0)};
    const ModSlider::Ptr m_stereo_dof_strength{ModSlider::create("WuWaStereo_DepthOfFieldStrength", 0.25f, 4.0f, 1.0f)};
    // Full VR has its own strength (test 3h: half looked right in full VR; since the
    // close-up camera changes, 3m: 1x looks best there too, as on the screens).
    const ModSlider::Ptr m_stereo_dof_strength_vr{ModSlider::create("WuWaStereo_DepthOfFieldStrengthFullVR", 0.25f, 4.0f, 1.0f)};
    // Close-up match within a shot: track the game camera's own moves from the cut (3i),
    // keep the cut's distance (3g), or follow the game's focus distance (3h).
    // The test plan's step card takes the controls card's place below you; off
    // shows the controls card as a public release does (no plan there).
    const ModToggle::Ptr m_show_step_card{ModToggle::create("WuWaSteps_ShowCard", true)};
    const ModCombo::Ptr m_lens_follow{ModCombo::create("WuWaControls_LensFollow", {"Track the camera", "Fixed per shot", "Follow the focus"}, 0)};
    struct LensStatus : ModString {
        LensStatus() : ModString{"WuWaControls_LensStatus", ""} {}
        mutable std::mutex mutex;
        std::string status;
        std::string get() const override { std::scoped_lock lock{mutex}; return status; }
        void set(const std::string& text) override { std::scoped_lock lock{mutex}; status=text.substr(0,240); }
        void config_load(const utility::Config&, bool) override { set(""); }
        void config_save(utility::Config&) override {}
    } m_lens_status;
    // Story camera nudge (02_WuWaVR_PolarControls.lua, 1.2.4): in story and dialogue shots in full VR,
    // L3 + Y / X (keyboard Page Up / Page Down) moves the eye along the game camera's view, on top of the
    // game camera and Close-up match; L3 + Y + X (Home) resets it. Back to zero at the next cut by default.
    const ModToggle::Ptr m_story_nudge{ModToggle::create("WuWaControls_StoryNudge", true)};
    const ModCombo::Ptr m_story_nudge_keep{ModCombo::create("WuWaControls_StoryNudgeKeep",
        {"Until the next cut", "For the whole scene"}, 0)};
    // A note with the buttons in the first story shots in full VR (test 19); after 3 notes, or once the
    // player has nudged, it turns itself off (WuWaVrMenuHost.cpp hint_active).
    const ModToggle::Ptr m_story_hint{ModToggle::create("WuWaControls_StoryNudgeHint", true)};
    const ModInt32::Ptr m_story_hint_shown{ModInt32::create("WuWaControls_StoryNudgeHintShown", 0)};
    std::atomic<uint64_t> m_story_reset_ms{}; // reset_story_nudge(); 0: never
    // Transient: 0 the keyboard keys held (1 nearer, -1 back, 2 reset, 0 none, game focused only; 2 also for
    // 400 ms after the menu's reset), 1 the plot is running (the detector's plot flag, whatever view or layout it serves), 2 the nudge now.
    struct StoryValue : ModString {
        WuWaControlsComponent& owner;
        int kind;
        mutable std::mutex mutex;
        std::string now_text;
        StoryValue(WuWaControlsComponent& o, int k, const char* name) : ModString{name, ""}, owner{o}, kind{k} {}
        std::string get() const override;
        void set(const std::string& text) override {
            if (kind == 2) { std::scoped_lock lock{mutex}; now_text = text.substr(0, 16); }
        }
        void config_load(const utility::Config&, bool) override {}
        void config_save(utility::Config&) override {}
    } m_story_keys{*this, 0, "WuWaControls_StoryNudgeKeys"}, m_story_scene_value{*this, 1, "WuWaControls_StoryScene"},
      m_story_nudge_now{*this, 2, "WuWaControls_StoryNudgeNow"};
    std::atomic<uint64_t> m_plot_seen_ms{}; // the last detector sample with the plot running; 0: none
    std::atomic<uint64_t> m_skill_seen_ms{}; // the last sample with the game's skill camera (an ultimate); 0: none
    // Lelouche, 4 Nov 2026: decoupled pitch keeps the game camera's tilt in story scenes and
    // ultimates, and the diorama gives way to the normal view during an ultimate. Taken once
    // per game frame (advance_auto_cinema), so both eyes and every pass of a frame agree.
    const ModToggle::Ptr m_pitch_scenes{ModToggle::create("WuWaControls_PitchInScenes", true)};
    const ModToggle::Ptr m_diorama_skills{ModToggle::create("WuWaControls_DioramaSkillPause", true)};
    std::atomic<bool> m_frame_pitch_paused{false}, m_frame_diorama_paused{false};
    // "Level the game camera now" (Comfort page): the comfort script levels the game camera once.
    struct LevelRequest : ModToggle {
        LevelRequest() : ModToggle{"WuWaControls_LevelCamera", false} {}
        std::atomic<bool> pending{false};
        std::string get() const override { return pending.load() ? "true" : "false"; }
        void set(const std::string& text) override { pending.store(text == "true" || text == "1"); }
        void config_load(const utility::Config&, bool) override { pending.store(false); }
        void config_save(utility::Config&) override {}
    } m_level_request;
    struct LevelStatus : ModString {
        LevelStatus() : ModString{"WuWaControls_LevelStatus", ""} {}
        mutable std::mutex mutex;
        std::string status;
        std::string get() const override { std::scoped_lock lock{mutex}; return status; }
        void set(const std::string& text) override { std::scoped_lock lock{mutex}; status = text.substr(0, 240); }
        void config_load(const utility::Config&, bool) override { set(""); }
        void config_save(utility::Config&) override {}
    } m_level_status;
    // Close-up near clip (utility/WuWaNearClip.hpp): in story close-ups nothing
    // nearer than this is drawn, in cm; 10 is the game's own value (off). The
    // camera script sends the per-shot value, already kept short of the person
    // in focus, as a transient request. Off by default since test 16: a plane
    // slices characters and props open (recorded 15 Oct).
    const ModSlider::Ptr m_closeup_near_clip{ModSlider::create("WuWaControls_CloseUpNearClip", 10.0f, 50.0f, 10.0f)};
    // Test 16: in close-ups, a character within reach of an eye and with no bone in
    // the 2D frame is hidden whole (camera script). Off by default; LT + RT, then Y.
    const ModToggle::Ptr m_hide_near{ModToggle::create("WuWaControls_HideNearCharacters", false)};
    // While hiding is off: a note naming the shortcut, once per scene, when the script
    // finds such a character (transient WuWaControls_NearSeen).
    const ModToggle::Ptr m_near_hint{ModToggle::create("WuWaControls_NearHint", true)};
    // Notes shown so far; the third turns the note off (WuWaVrMenuHost.cpp hint_active).
    const ModInt32::Ptr m_near_hint_shown{ModInt32::create("WuWaControls_NearHintShown", 0)};
    struct NearSeen : ModString {
        NearSeen() : ModString{"WuWaControls_NearSeen", ""} {}
        std::string get() const override { return {}; }
        void set(const std::string&) override { wuwa_near_clip::near_seen_ms.store(GetTickCount64()); }
        void config_load(const utility::Config&, bool) override {}
        void config_save(utility::Config&) override {}
    } m_near_seen;
    struct NearClipNow : ModString {
        NearClipNow() : ModString{"WuWaControls_NearClipNow", "0"} {}
        mutable std::mutex mutex;
        std::string text{"0"};
        std::string get() const override { std::scoped_lock lock{mutex}; return text; }
        void set(const std::string& value) override {
            { std::scoped_lock lock{mutex}; text = value.substr(0, 16); }
            wuwa_near_clip::request(value);
        }
        void config_load(const utility::Config&, bool) override { set("0"); }
        void config_save(utility::Config&) override {}
    } m_near_clip_now;

    // Outside control recovery: resetting camera/input does not reset language.
    const ModString::Ptr m_language{ModString::create("WuWaLocale", "en")};
    const ModCombo::Ptr m_video_fps{ModCombo::create("WuWaRecording_FPS", {"30 fps", "45 fps", "60 fps"}, 0)};
    // 1536 and 2048 (1.2.5): SteamVR only; 2048 makes a 4096x2048 side-by-side video, the widest H.264 allows.
    const ModCombo::Ptr m_video_width{ModCombo::create("WuWaRecording_Width", {"720", "1024", "1280", "1536", "2048"}, 1)};
    const ModToggle::Ptr m_video_telemetry{ModToggle::create("WuWaRecording_Telemetry", true)};
    // 1.2.6: what the game shows (quest, dialogue, banners, map, character) rides on the telemetry rows
    // (mod/lua/wuwa_scene_log.lua); the launcher writes it as scene.txt next to the video. Never the UID.
    const ModToggle::Ptr m_video_scene{ModToggle::create("WuWaRecording_SceneInfo", true)};
    // 1.2.5: what the PC plays, as the video's sound track (SteamVR recordings).
    const ModToggle::Ptr m_video_sound{ModToggle::create("WuWaRecording_Sound", true)};
    // 1.2.6: a microphone mixed into that track and saved alone as microphone.wav (SteamVR recordings). "" none (the
    // default: never record a voice unasked), "default" the one Windows records from, or a Windows endpoint ID from
    // the launcher's list (kept when the list changes); its level in percent, 100 as it comes.
    const ModString::Ptr m_video_microphone{ModString::create("WuWaRecording_Microphone", "")};
    const ModSlider::Ptr m_video_mic_volume{ModSlider::create("WuWaRecording_MicVolume", 0.0f, 300.0f, 100.0f)};
    // 1.2.6: each source also alone beside the video, raw, for edits: game.wav (what the PC plays) and microphone.wav.
    // On by default (owner, 22 Oct: more to work with after recording); about 60 MB per 5-minute part.
    const ModToggle::Ptr m_video_sound_files{ModToggle::create("WuWaRecording_SoundFiles", true)};
    // Side by side (both eyes, for finding problems), showcase (the left eye as a steadied 16:9 video), or one eye's
    // whole view (1.2.6: the side-by-side field of view in one picture; the showcase crop gives some up).
    const ModCombo::Ptr m_video_style{ModCombo::create("WuWaRecording_Style",
        {"Both eyes, side by side", "Showcase: one eye, steady, 16:9", "Left eye, whole view", "Right eye, whole view"}, 0)};
    // Where the showcase video looks, degrees from where the head points (negative lower). Test 18c: level with
    // the head read as too high, 23 degrees down as too low; people look a little below the head's direction.
    const ModSlider::Ptr m_showcase_pitch{ModSlider::create("WuWaRecording_ShowcasePitch", -40.0f, 20.0f, -12.0f)};
    // 1.2.7: the launcher ends a recording when the game averages under this many fps for this many seconds of the
    // time it holds SteamVR's scene (owner, 25 Oct: full VR could sink to a few fps while recording until the game
    // was closed). 5 fps for 20 s: loading freezes in the owner's recordings lasted up to ~10 s.
    const ModToggle::Ptr m_video_slow_stop{ModToggle::create("WuWaRecording_SlowStop", true)};
    const ModSlider::Ptr m_video_slow_fps{ModSlider::create("WuWaRecording_SlowFps", 1.0f, 20.0f, 5.0f)};
    const ModSlider::Ptr m_video_slow_seconds{ModSlider::create("WuWaRecording_SlowSeconds", 5.0f, 60.0f, 20.0f)};
    // The rule as the launcher takes it: {fps, seconds}, 0 fps when off.
    std::pair<int,int> slow_rule() const;
    // The notice after the launcher ended a recording for that (20 s, over everything else in the overlay).
    void draw_slow_recording_notice(ImDrawList* list, ImVec2 size);
    int64_t m_slow_notice_ms{};
    // Until when (GetTickCount64) the notice shows; it also brings the overlay panel up (status_warning_visible).
    std::atomic<uint64_t> m_slow_notice_until{0};
    bool slow_notice_active() const;
    wuwa_video::SlowStop m_slow_notice;
    // 1.2.4: a new key, off by default. The old one was on for everyone, and in live play the smoothing made
    // the window trail head turns ("lead-lag"); OBS users switch it on for recordings.
    const ModToggle::Ptr m_steady_desktop{ModToggle::create("WuWaRecording_SteadyWindow", false)};
    const ModSlider::Ptr m_steady_desktop_seconds{ModSlider::create("WuWaRecording_SteadySeconds", 0.05f, 1.0f, 0.35f)};
    // The HUD in the desktop window: where the headset shows it (utility/WuWaDesktopHud.hpp), or over the whole
    // window like a flat monitor (UEVR's spectator view).
    const ModCombo::Ptr m_desktop_hud{ModCombo::create("WuWaRecording_DesktopHud", {"As in the headset", "Flat, like a monitor"}, 0)};
    wuwa_video::Client m_video;
    const ModToggle::Ptr m_enabled{ModToggle::create("WuWaControls_Enabled", true)};
    const ModToggle::Ptr m_keep_camera{ModToggle::create("WuWaControls_KeepCameraOnFocusLoss", true)};
    // The mouse stays inside the game window while it is in front, as in the flat game (WuWaCursorClip.hpp).
    const ModToggle::Ptr m_keep_mouse{ModToggle::create("WuWaControls_KeepMouseInWindow", true)};
    wuwa_cursor_clip::State m_mouse_clip{};
    void update_mouse_clip();
    // Native stereo: give the second eye the first eye's LOD distance factor and FOV so
    // far foliage and props switch LOD together (the game builds the second eye with 90).
    const ModToggle::Ptr m_sync_eye_lod{ModToggle::create("WuWaStereo_SyncEyeLod", true)};
    // Native stereo, game 4.0: the second eye renews its distant sun shadows together with the first eye
    // (WuWaShadowFollow40.hpp). Always wanted, so it has no menu entry; config.txt and the tests can turn it off.
    const ModToggle::Ptr m_sync_eye_shadows{ModToggle::create("WuWaStereo_SyncEyeShadows", true)};
    // Bounded lighting-volume refresh; not a general material or NPC rim repair.
    const ModToggle::Ptr m_refill_far_lighting{ModToggle::create("WuWaStereo_RefillFarLighting", true)};
    // Screen-space ambient occlusion shades the two eyes differently with off-centre eye
    // frustums (rocks, hills, roofs; Lelouche, 9 Oct 2026). While it renders, OpenXR
    // renders symmetric frustums (VR::get_effective_horizontal_projection_override), so
    // it is on by default from 1.2.2; off sets r.AmbientOcclusionLevels 0 (CVarManager.cpp).
    // Cost measured 13 Oct 2026: about 2.2 ms a frame (7%), simulator, 3292 px per eye.
    const ModToggle::Ptr m_ambient_occlusion{ModToggle::create("WuWaStereo_AmbientOcclusion", true)};
    // Configs saved before 1.2.2 hold the old default (off). 1 = moved to the new default.
    const ModInt32::Ptr m_ambient_occlusion_default{ModInt32::create("WuWaStereo_AmbientOcclusionDefault", 0)};
    std::atomic<bool> m_ao_rendering{false};
    // Full VR: terrain LOD by distance (r.Landscape.KuroLODMode 1), so the ground near the
    // player keeps the holes for stone steps and ledges; the screens keep the game's value.
    // Why and evidence: utility/WuWaTerrainLodPolicy.hpp (18 Oct 2026).
    const ModToggle::Ptr m_terrain_detail{ModToggle::create("WuWaStereo_FullTerrainDetail", true)};
    const ModToggle::Ptr m_flat_detail_distance{ModToggle::create("WuWaStereo_FlatDetailDistance", true)};
    const ModToggle::Ptr m_steady_objects{ModToggle::create("WuWaStereo_SteadyObjects", true)};
    // Full VR: the game's cutscene letterbox bars (Graphics > Cutscene Mode on letterbox) are two
    // textures in UiView_BlackFadeScreen_Prefab; wuwa_cutscene_bars.lua sets their alpha to 0 while
    // they are letterbox-sized. The screens keep the game's bars. Evidence: 18 Oct 2026 (Steam copy).
    const ModToggle::Ptr m_hide_cutscene_bars{ModToggle::create("WuWaStereo_HideCutsceneBars", true)};
    struct RimToggle : ModToggle {
        RimToggle() : ModToggle{"WuWaStereo_SuppressNpcRim", false} {}
        std::atomic<bool> requested{false};
        std::string get() const override { return requested.load() ? "true" : "false"; }
        void set(const std::string& text) override { requested.store(text == "true" || text == "1"); }
        void config_load(const utility::Config& cfg, bool defaults) override {
            requested.store(defaults ? false : cfg.get<bool>(get_config_name()).value_or(false));
        }
        void config_save(utility::Config& cfg) override { cfg.set<bool>(get_config_name(), requested.load()); }
        bool draw(std::string_view name) override {
            bool value = requested.load();
            const bool changed = ImGui::Checkbox(name.data(), &value);
            if (changed) requested.store(value);
            return changed;
        }
    } m_suppress_npc_rim;
    const ModToggle::Ptr m_recenter_position{ModToggle::create("WuWaControls_RecenterPosition", true)};
    const ModCombo::Ptr m_camera{ModCombo::create("WuWaControls_CameraMode", {"Game camera", "Fixed third person", "Freecam", "First person"}, 0)};
    // The last camera that was not the freecam. Settings are saved as they change, and a game that starts in the freecam
    // looks broken: the character does not move. So the freecam is saved as the camera it was entered from.
    int32_t m_camera_before_free{};
    const ModCombo::Ptr m_mesh{ModCombo::create("WuWaControls_MeshMode", {"Keep entire character visible", "Hide body in first person", "Hide head bones; keep body", "Hide body; keep original shadows", "Hide head bones; full shadow copy"}, 4)};
    const ModToggle::Ptr m_mouse{ModToggle::create("WuWaControls_MouseAssist", true)};
    const ModToggle::Ptr m_auto_mouse{ModToggle::create("WuWaControls_AutoMouseMenus", false)};
    const ModToggle::Ptr m_warn_hidden_ui{ModToggle::create("WuWaControls_WarnHiddenUI", true)};
    const ModToggle::Ptr m_walk{ModToggle::create("WuWaControls_PolarWalk", false)};
    const ModSlider::Ptr m_fixed_distance{ModSlider::create("WuWaControls_FixedDistance", -100.0f, 1500.0f, 150.0f)};
    const ModSlider::Ptr m_fixed_height{ModSlider::create("WuWaControls_FixedHeight", -100.0f, 400.0f, 30.0f)};
    const ModSlider::Ptr m_free_speed{ModSlider::create("WuWaControls_FreeSpeed", 10.0f, 3000.0f, 600.0f)};
    const ModSlider::Ptr m_free_turn{ModSlider::create("WuWaControls_FreeTurn", 10.0f, 300.0f, 90.0f)};
    const ModCombo::Ptr m_free_style{ModCombo::create("WuWaControls_FreeStyle", {"Polar fly", "Hover drone (inertia)", "Plane FPV", "Acro drone (manual)"}, 0)};
    const ModSlider::Ptr m_drone_response{ModSlider::create("WuWaControls_DroneResponse",0.5f,20.0f,6.0f)};
    const ModSlider::Ptr m_plane_speed{ModSlider::create("WuWaControls_PlaneSpeed",0.0f,3000.0f,300.0f)};
    const ModToggle::Ptr m_flight_roll{ModToggle::create("WuWaControls_FlightRoll",false)};
    const ModCombo::Ptr m_acro_throttle{ModCombo::create("WuWaControls_AcroThrottle", {"Right trigger (Xbox)", "Left stick Y (Mode 2)"}, 0)};
    const ModSlider::Ptr m_acro_rate{ModSlider::create("WuWaControls_AcroRate",30.0f,1000.0f,360.0f)};
    const ModSlider::Ptr m_acro_yaw_rate{ModSlider::create("WuWaControls_AcroYawRate",30.0f,720.0f,180.0f)};
    const ModSlider::Ptr m_acro_expo{ModSlider::create("WuWaControls_AcroExpo",0.0f,0.9f,0.35f)};
    const ModSlider::Ptr m_acro_thrust{ModSlider::create("WuWaControls_AcroThrust",1.1f,10.0f,4.0f)};
    const ModSlider::Ptr m_acro_drag{ModSlider::create("WuWaControls_AcroDrag",0.0f,3.0f,0.2f)};
    const ModSlider::Ptr m_acro_tilt{ModSlider::create("WuWaControls_AcroTilt",0.0f,60.0f,15.0f)};
    const ModToggle::Ptr m_acro_invert_pitch{ModToggle::create("WuWaControls_AcroInvertPitch",false)};
    const ModToggle::Ptr m_free_collision{ModToggle::create("WuWaControls_FreeCollision",false)};
    const ModToggle::Ptr m_collision_complex{ModToggle::create("WuWaControls_CollisionComplex",true)};
    const ModSlider::Ptr m_collision_radius{ModSlider::create("WuWaControls_CollisionRadius",1.0f,50.0f,10.0f)};
    const ModSlider::Ptr m_fp_forward{ModSlider::create("WuWaControls_FirstForward", -100.0f, 100.0f, 5.0f)};
    const ModSlider::Ptr m_fp_right{ModSlider::create("WuWaControls_FirstRight", -100.0f, 100.0f, 0.0f)};
    const ModSlider::Ptr m_fp_up{ModSlider::create("WuWaControls_FirstUp", -100.0f, 100.0f, 9.0f)};
    const ModToggle::Ptr m_fp_animation{ModToggle::create("WuWaControls_FollowHeadAnimation", false)};
    const ModCombo::Ptr m_fp_motion{ModCombo::create("WuWaControls_FirstMotion", {"Custom / saved behavior", "Comfort: stable height, level horizon", "Animated position + stick pitch", "Full animation rotation (experimental)"}, 0)};
    // The motion L3 + D-pad Down goes back to from full animation (the camera script writes it), also after a restart.
    const ModInt32::Ptr m_fp_motion_before{ModInt32::create("WuWaControls_FirstMotionBefore", 2)};
    const ModCombo::Ptr m_fp_look{ModCombo::create("WuWaControls_FullFollowLook", {"Exact animation (stick does not steer view)", "Right-stick pitch; animated yaw and roll", "Use game view while either stick moves"}, 2)};
    const ModToggle::Ptr m_fp_smooth{ModToggle::create("WuWaControls_SmoothFullFollow",true)};
    const ModSlider::Ptr m_fp_blend_time{ModSlider::create("WuWaControls_FullFollowBlendTime",0.05f,0.75f,0.2f)};
    const ModToggle::Ptr m_fp_late{ModToggle::create("WuWaControls_LateHeadUpdate", false)};
    const ModToggle::Ptr m_fp_horizon{ModToggle::create("WuWaControls_LevelFirstPerson", true)};
    // Controls cards (1.2.0, replacing the four-page sheet): hold L3, or LT + RT,
    // for half a second and a card rises under your view, lighting each button
    // as it is used; L3 + Menu keeps it open. New keys, so a saved "sheet
    // always on" does not pin the new card open.
    const ModToggle::Ptr m_cards{ModToggle::create("WuWaControls_Cards", true)};
    // Pinned from the start, low enough to stay out of the HUD's way (test 3n).
    const ModToggle::Ptr m_pin_card{ModToggle::create("WuWaControls_PinCard", true)};
    const ModSlider::Ptr m_card_width{ModSlider::create("WuWaControls_CardWidth", 0.5f, 1.6f, 0.9f)};
    // Where the card rises: degrees below the line of sight, and how far away.
    const ModSlider::Ptr m_card_below{ModSlider::create("WuWaControls_CardBelow", 15.0f, 75.0f, 50.0f)};
    // 1.2.6 (Lelouche, 23 Oct: keep the card but out of the way): below the line of sight, or the same angle above.
    const ModCombo::Ptr m_card_place{ModCombo::create("WuWaControls_CardPlace", {"Below your view", "Above your view"}, 0)};
    const ModSlider::Ptr m_card_distance{ModSlider::create("WuWaControls_CardDistance", 0.5f, 1.5f, 0.9f)};
    // The line after a view switch shows for five switches, then stays off
    // until turned back on.
    const ModToggle::Ptr m_view_hints{ModToggle::create("WuWaControls_ViewHints", true)};
    const ModInt32::Ptr m_view_hints_shown{ModInt32::create("WuWaControls_ViewHintsShown", 0)};
    // With Reality Runner open, walking starts a run and a long pause ends it (WuWaRunMarker.hpp).
    const ModToggle::Ptr m_run_auto{ModToggle::create("WuWaRun_Auto", true)};
    // A one-line tip shows on the first three launches.
    const ModInt32::Ptr m_tips_shown{ModInt32::create("WuWaControls_TipsShown", 0)};
    // 1.2.7: the VR setup (WuWaVrMenuHost) opens once play starts in the headset until it is answered or
    // skipped; it then saves its version here. 0: never.
    const ModInt32::Ptr m_setup_version{ModInt32::create("WuWaSetup_Version", 0)};
    // Keyboard and mouse (1.2.7): the VR key, held like L3 (0 off, 1 the key left of 1, 2 Right Ctrl); WASD
    // and the mouse flying the freecam; and its mouse look speed (1 = 0.05 degrees per mouse count, about
    // 40 degrees per inch at 800 dpi; a first guess, to be felt in the headset).
    const ModCombo::Ptr m_kb_vr_key{ModCombo::create("WuWaControls_KeyboardVrKey", {"Off", "Key left of 1", "Right Ctrl"}, 1)};
    // Which button or key each shortcut has (4.0.2, utility/WuWaShortcutKeys.hpp), one setting each.
    std::array<ModCombo::Ptr, wuwa_shortcut_keys::pad.size()> m_pad_places{};
    std::array<ModCombo::Ptr, wuwa_shortcut_keys::keyboard.size()> m_key_places{};
    wuwa_shortcut_keys::Swapper<wuwa_shortcut_keys::pad.size()> m_pad_swapper{
        wuwa_shortcut_keys::standard(wuwa_shortcut_keys::pad), static_cast<int>(wuwa_shortcut_keys::buttons.size())};
    wuwa_shortcut_keys::Swapper<wuwa_shortcut_keys::keyboard.size()> m_key_swapper{
        wuwa_shortcut_keys::standard(wuwa_shortcut_keys::keyboard), static_cast<int>(wuwa_shortcut_keys::keys.size())};
    void settle_shortcuts();
    // For the camera script: which button each controller shortcut is on, "" as shipped.
    struct PadMapValue : ModString {
        PadMapValue() : ModString{"WuWaControls_PadMap", ""} {}
        std::string get() const override { return wuwa_shortcut_keys::for_script(wuwa_shortcut_keys::in_use()); }
        void set(const std::string&) override {}
        void config_load(const utility::Config&, bool) override {}
        void config_save(utility::Config&) override {}
    } m_pad_map;
    const ModToggle::Ptr m_kb_flight{ModToggle::create("WuWaControls_KeyboardFlight", true)};
    const ModSlider::Ptr m_free_mouse{ModSlider::create("WuWaControls_FreeMouse", 0.1f, 5.0f, 1.0f)};
    // Keyboard players' own first-launch tips (hold the VR key...), counted apart from the controller tips.
    const ModInt32::Ptr m_kb_tips_shown{ModInt32::create("WuWaControls_KeyboardTipsShown", 0)};
    // For the camera script: "kb1,<generation>,<flags>,<flight keys>,<mouse x>,<mouse y>,<freecam>,<first
    // person>,<fixed camera>,<animation>". Flags: 1 the VR key is held, 2 the keys fly the freecam now.
    // The last four count presses; the script acts when one grows and resyncs when the generation changes.
    struct KeyboardValue : ModString {
        WuWaControlsComponent& owner;
        explicit KeyboardValue(WuWaControlsComponent& o) : ModString{"WuWaControls_Keyboard", ""}, owner{o} {}
        std::string get() const override;
        void set(const std::string&) override {}
        void config_load(const utility::Config&, bool) override {}
        void config_save(utility::Config&) override {}
    } m_keyboard_value{*this};
    mutable std::mutex m_kb_mutex;
    wuwa_keyboard::State m_kb;              // window thread writes, others read (m_kb_mutex)
    uint64_t m_kb_vr_since{};               // when the VR key went down (m_kb_mutex)
    bool m_kb_swallow_char{};               // the next WM_CHAR belongs to a swallowed key (window thread)
    std::array<uint32_t, wuwa_keyboard::action_count> m_kb_done{}; // presses acted on (frame thread)
    long long m_kb_wheel_done{};
    bool m_kb_reset_held{};                 // E + Q held: this press already reset the height
    int m_kb_mono_return{-1};               // the view ` + 2 left for mono theatre (0 full VR, 1 stereo screen)
    std::atomic<uint64_t> m_kb_wheel_lit{}; // when the VR key + wheel last did something (lights its row)
    void advance_keyboard(float delta);
    void run_keyboard_action(wuwa_keyboard::Action action);
    wuwa_keyboard::Context keyboard_context() const;
    // Hands the card the VR key's and the freecam keys' names on the current layout (cached per layout).
    void update_key_names() const;
    // What the camera script reports held: "l3:<buttons>:<lt>:<rt>", "views:..." or nothing.
    struct CardValue : ModString {
        CardValue() : ModString{"WuWaControls_Card", ""} {}
        mutable std::mutex mutex;
        std::string held;
        std::string get() const override { std::scoped_lock lock{mutex}; return held; }
        void set(const std::string& text) override { std::scoped_lock lock{mutex}; held = text.substr(0, 64); }
        void config_load(const utility::Config&, bool) override { set(""); }
        void config_save(utility::Config&) override {}
    } m_card;
    // What the camera script reports: true while first person places the camera. The diorama then keeps the view
    // in the character's head instead of using its own camera offsets (VR::diorama_camera). Session only.
    struct FirstPersonCameraValue : ModString {
        FirstPersonCameraValue() : ModString{"WuWaControls_FirstPersonCamera", ""} {}
        std::atomic<bool> on{false};
        std::string get() const override { return on.load(std::memory_order_relaxed) ? "true" : "false"; }
        void set(const std::string& text) override { on.store(text == "true" || text == "1", std::memory_order_relaxed); }
        void config_load(const utility::Config&, bool) override { on.store(false, std::memory_order_relaxed); }
        void config_save(utility::Config&) override {}
    } m_first_person_camera;
    // Asked by the overlay and the UI frame (both on the present thread).
    mutable std::mutex m_card_mutex;
    mutable bool m_card_up{};
    mutable uint64_t m_card_since{}, m_card_released{};
    mutable Matrix4x4f m_card_anchor{1.0f};
    // The level direction from the card back to where the head was (its yaw).
    mutable glm::vec3 m_card_back{0.0f, 0.0f, 1.0f};
    // Which of the five view hints is showing.
    mutable int m_view_hint{};
    mutable int m_view_seen{-1};
    mutable uint64_t m_view_chip_until{};
    wuwa_sheet::CardState m_card_last{};
    std::atomic<uint64_t> m_tip_until{};
    uint64_t m_tip_eligible_since{};
    bool m_tip_done{};
    uint64_t m_setup_eligible_since{};
    bool m_setup_tried{}; // opened (or not needed) this launch
    bool held_card(wuwa_sheet::CardState& state) const;
    bool card_visible() const;
    Matrix4x4f card_anchor(glm::vec3& back) const;
    // 0 nothing, 1 the first-launch tip, 2 the view-switch chip.
    int tip_kind() const;
    void update_tip();
    void update_setup();
    // Play has started in the headset: the comfort script reporting, the game focused, no game menu or warning.
    bool playing_in_headset() const;
    // Privacy is deliberately outside the control-reset allowlist. Resetting
    // camera/input settings must not accidentally reveal a creator's ID.
    // 0 shows the player ID; 1 and 2 keep the game from drawing it, at any time (utility/WuWaPrivacy.hpp). Until 4.0.0
    // they said when black boxes showed: while the launcher records, or always. Both stay, so an older version reads the
    // file as before.
    const ModCombo::Ptr m_privacy{ModCombo::create("WuWaPrivacy_Mode",{"Off","While recording","Always"},1)};
    // Set on the UI thread from the launcher's status, read by the render thread.
    std::atomic<bool> m_recording_live{false};
    // When the launcher last confirmed a recording (GetTickCount64). An unreadable or stale status still counts as
    // recording for a while after it: the recorder runs on while the launcher lags (refresh_recording_live).
    std::atomic<uint64_t> m_recording_live_seen{0};
    std::atomic<uint64_t> m_recording_stop_asked{0};
    void refresh_recording_live();
    // Between the finder and wuwa_uid_hide.lua, never saved: the list of texts to hide, the game's text class from the
    // script, and its word that the ID stays hidden.
    struct IdTexts : ModString {
        IdTexts() : ModString{"WuWaPrivacy_Texts", ""} {}
        mutable std::mutex mutex;
        std::string list;
        void publish(std::string value) { std::scoped_lock lock{mutex}; list = std::move(value); }
        std::string get() const override { std::scoped_lock lock{mutex}; return list; }
        void set(const std::string&) override {}
        void config_load(const utility::Config&, bool) override {}
        void config_save(utility::Config&) override {}
    } m_id_texts;
    struct IdTextClass : ModString {
        IdTextClass() : ModString{"WuWaPrivacy_TextClass", ""} {}
        std::string get() const override { return {}; }
        void set(const std::string& address) override;
        void config_load(const utility::Config&, bool) override {}
        void config_save(utility::Config&) override {}
    } m_id_text_class;
    struct IdHidden : ModString {
        IdHidden() : ModString{"WuWaPrivacy_Hidden", ""} {}
        wuwa_privacy::Confirmed confirmed;
        std::string get() const override { return {}; }
        void set(const std::string& value) override { confirmed.report(value == "1", GetTickCount64()); }
        void config_load(const utility::Config&, bool) override {}
        void config_save(utility::Config&) override {}
    } m_id_hidden;
    // The places outside the HUD: ESC menu, profile, friends list, shop, photo mode.
    const ModToggle::Ptr m_privacy_profile{ModToggle::create("WuWaPrivacy_ProfileID",true)};

    struct MouseState { bool active{}, utility{}; int buttons{}, x{}, y{}; };
    std::atomic<uint64_t> m_pad_used_ms{}; // the camera script last reported a pressed button or moved stick
    mutable std::mutex m_bridge_mutex;
    MouseState m_mouse_state{};
    bool m_game_menu{};
    bool m_recenter_pending{}, m_screenshot_pending{};
    std::string m_script_status{"Camera script has not reported yet."};
    std::chrono::steady_clock::time_point m_received{}, m_last_frame{}, m_utility_begin{};
    bool m_left_down{}, m_utility_held{}, m_tab_down{}, m_input_armed{};
    wuwa_controls::MouseRearm m_mouse_rearm;
    std::array<bool, 4> m_keys{};
    int m_previous_buttons{};
    float m_mouse_x{}, m_mouse_y{}, m_scroll{};
    wuwa_controls::Recovery m_recovery;
    wuwa_shipped::Values m_shipped; // the package's own settings, read once with the first config
    struct RecordedView {
        int32_t index{-1};
        std::array<double,3> position{}, rotation{};
        uint64_t clock_ms{};
    };
    std::array<RecordedView,3> m_recorded_views{};
    std::string m_pose_recording_id;
    uint64_t m_pose_recording_session{};
    wuwa_pose_pair::Pair m_recorded_pose_pair{};
    uint64_t m_next_pose_constructor_emit_ms{};
    std::atomic<uint64_t> m_pose_capture_lock_misses{};
    std::string m_recovery_status;
    wuwa_controls::Settings control_settings() const;
    void apply_control_settings(const wuwa_controls::Settings& settings);
    void release_input();
    void recenter(bool reset_position);
};

} // namespace vrmod
