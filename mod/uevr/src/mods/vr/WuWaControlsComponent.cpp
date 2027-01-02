#define NOMINMAX
#include "utility/WuWaLocalizedUI.hpp"
#include "utility/WuWaMenuSignals.hpp"
#include "WuWaControlsComponent.hpp"
#include "../VR.hpp"
#include "../FrameworkConfig.hpp"
#include "../WindowMode.hpp"
#include "utility/WuWaTestControl.hpp"
#include "utility/WuWaClvRefresh.hpp"
#include "utility/WuWaRunMarker.hpp"
#include "utility/WuWaShortcutSheet.hpp"
#include "utility/WuWaStereoBasePose.hpp"
#include "utility/WuWaPlaytestControl.hpp"
#include "utility/WuWaLguiProbe.hpp"
#include "utility/WuWaInputActivity.hpp"
#include "utility/WuWaPad3D.hpp"
#include "utility/WuWaPadFocus.hpp"
#include "utility/WuWaStatusText.hpp"
#include "utility/WuWaSettingsFile.hpp"
#include "WuWaVrMenuHost.hpp"
#include "../UObjectHook.hpp"
#include "Mods.hpp"
#include <sdk/FProperty.hpp>
#include <sdk/UClass.hpp>
#include <sdk/UObject.hpp>
#include <nlohmann/json.hpp>
#include <glm/gtx/transform.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string_view>

void wuwa_playtest::draw_controls(const std::filesystem::path& profile) {
    // This panel is independent of rendering/settings. Opening it only polls
    // the helper; results are written only by an explicit acknowledged action.
    static Client client;
    static std::string displayed_session,submitted_note,submitted_note_id;
    static std::array<char,2049> draft{};
    static int selected{};
    static bool confirm_finish{},review_draft{};
    client.poll(profile);
    ImGui::PushID("WuWaPlaytestPanel");
    wuwa_ui::TextWrapped("Start a developer playtest in the launcher, then save your observations here. Nothing passes automatically.");
    const auto reply=client.acknowledgement();
    if (!submitted_note_id.empty() && reply.value("id",std::string{})==submitted_note_id) {
        if (reply.value("ok",false) && std::string{draft.data()}==submitted_note) {
            draft.fill('\0');review_draft=false;
        }
        submitted_note_id.clear();
    }
    const auto message=client.message();
    if (!message.empty()) {
        if (client.failed()) wuwa_ui::TextColored(ImVec4{1.0f,0.7f,0.55f,1.0f},"%s",message.c_str());
        else wuwa_ui::TextWrapped("%s",message.c_str());
    }
    if (!client.available()) {
        wuwa_ui::TextWrapped("No active playtest connection. Keep the launcher running and open Developer playtests to start or resume a session.");
        const auto error=client.connection_error();
        if (!error.empty()) wuwa_ui::TextWrapped("%s",error.c_str());
        if (draft[0]) wuwa_ui::TextWrapped("Your unsent note is retained in this menu until the game closes.");
        ImGui::PopID();return;
    }
    const auto session=client.session();
    const auto session_id=session.at("id").get<std::string>();
    if (displayed_session!=session_id) {
        review_draft=draft[0]!='\0';displayed_session=session_id;selected=0;confirm_finish=false;
    }
    const auto& checks=session.at("checks");
    selected=std::clamp(selected,0,static_cast<int>(checks.size())-1);
    const auto localized=[](const nlohmann::json& text) {
        const auto language=wuwa_l10n::language();
        if (text.contains(language) && text.at(language).is_string()) return text.at(language).get<std::string>();
        if (language=="zh-Hans" && text.contains("zh") && text.at("zh").is_string()) return text.at("zh").get<std::string>();
        return text.at("en").get<std::string>();
    };
    wuwa_ui::TextWrapped("Selected build: %s",session.at("build_name").get<std::string>().c_str());
    wuwa_ui::TextWrapped("The selected package is recorded; this is not proof of the DLL loaded by the game.");
    ImGui::BeginDisabled(client.pending());
    const auto preview=localized(checks.at(selected).at("title"));
    if (ImGui::BeginCombo(wuwa_l10n::label("Checklist item").c_str(),preview.c_str())) {
        for (size_t index=0;index<checks.size();++index) {
            ImGui::PushID(static_cast<int>(index));
            const auto label=localized(checks.at(index).at("title"));
            if (ImGui::Selectable(label.c_str(),selected==static_cast<int>(index))) selected=static_cast<int>(index);
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    const auto& check=checks.at(selected);
    const auto item_id=check.at("id").get<std::string>();
    wuwa_ui::TextWrapped("%s",localized(check.at("instructions")).c_str());
    const auto status=check.at("status").get<std::string>();
    const char* status_label=status=="pass" ? N_("Pass") : status=="fail" ? N_("Fail") : status=="blocked" ? N_("Blocked") : N_("Not tested");
    wuwa_ui::TextWrapped("Current result: %s",wuwa_l10n::text(status_label).c_str());
    for (const auto& choice:std::array<std::array<const char*,2>,4>{{
            {{"Pass","pass"}},{{"Fail","fail"}},{{"Blocked","blocked"}},{{"Not tested","not_tested"}}}}) {
        if (wuwa_ui::Button(choice[0])) client.submit(profile,session_id,"result",item_id,choice[1]);
        if (std::string_view{choice[1]}!="not_tested") ImGui::SameLine();
    }
    if (review_draft) wuwa_ui::TextWrapped("The session changed. Review your unsent note before adding it to this session.");
    ImGui::InputTextMultiline(wuwa_l10n::label("Observation").c_str(),draft.data(),draft.size(),ImVec2(-1,90));
    wuwa_ui::TextWrapped("Use a keyboard for text. Voice notes require explicit microphone consent in the developer web panel.");
    if (wuwa_ui::Button("Save observation")) {
        if (client.submit(profile,session_id,"note",item_id,draft.data())) {
            submitted_note=draft.data();submitted_note_id=client.pending_id();
        }
    }
    ImGui::SameLine();
    if (wuwa_ui::Button("Discard unsent note")) { draft.fill('\0');review_draft=false; }
    if (wuwa_ui::Button("Link latest recording")) client.submit(profile,session_id,"link-recording");
    wuwa_ui::TextWrapped("Linking saves the recording ID only. Review the video and add precise timestamps in the launcher.");
    ImGui::Separator();
    wuwa_ui::TextWrapped("Finish only when you are done. Untested checks remain Not tested; no result is inferred from notes.");
    ImGui::Checkbox(wuwa_l10n::label("I understand that untested checks remain Not tested").c_str(),&confirm_finish);
    ImGui::BeginDisabled(!confirm_finish || client.voice_busy() || draft[0]!='\0');
    if (wuwa_ui::Button("Finish playtest")) {
        if (client.submit(profile,session_id,"finish","","",true)) confirm_finish=false;
    }
    ImGui::EndDisabled();
    if (client.voice_busy()) wuwa_ui::TextWrapped("Stop the voice note or transcription in the launcher before finishing.");
    if (draft[0]) wuwa_ui::TextWrapped("Save or discard your unsent note before finishing.");
    ImGui::EndDisabled();
    ImGui::PopID();
}

namespace vrmod {
namespace {
constexpr const char* sheet[][2] = {
    {N_("GENERAL"), N_("CAMERA")},
    {N_("L3 + R3    WuWa VR menu"), N_("L3 + RB    Game / fixed camera")},
    {N_("L3 + A     Recenter view / portal"), N_("L3 + Y/X   Height; in story: nearer / back")},
    {N_("L3 + LT / F7   Portal on / off"), N_("L3 + RT    Diorama on / off")},
    {N_("LT + RT, R3: full VR / stereo (hold: mono)"), N_("LT + RT, L3: blur (hold: stereo screen)")},
    {N_("Double L3  Windows screenshot"), N_("LB + LT/RT Fixed camera farther / closer")},
    {N_("Double R3  Freecam on / off"), N_("Freecam: left stick moves, right looks")},
    {N_("L3 + B     Show / hide game UI"), N_("Freecam: LT rises, RT boosts speed")},
    {N_("L3 + View  First person on / off"), N_("Freecam: LB descends; double RT = turbo")},
    {N_("L3 + Menu  Keep the controls card open"), N_("L3 + D-pad Down: animation follow on / off (first person)")},
    {N_("Hold L3: controls card"), N_("Hold LT + RT: views card")},
    {N_("Hold RB: full speed if Walk by default is on"), N_("LB + R3: V once; hold 0.8 s for Tab wheel")},
    {N_("L3 + LB    Toggle HUD / mouse adjustment"), N_("Release all controls after entering/leaving")},
    {N_("WHILE ADJUSTMENT IS ON"), N_("HUD POSITION")},
    {N_("Left stick Cursor    A Click    B Back"), N_("LT/RT      HUD nearer / farther")},
    {N_("X + stick  Scroll    D-pad Move map"), N_("LB/RB      HUD down / up")},
    {N_("L3 + LB    Return to normal game controls"), N_("LB + R3 utility shortcut remains available outside adjustment")},
};
// Keys and mouse moves sent here (controller mouse mode, the screenshot) carry this tag, so the keyboard
// shortcuts never take them for the player's own (GetMessageExtraInfo, RAWMOUSE::ulExtraInformation).
constexpr ULONG_PTR sent_by_mod = 0x57755761;
void key(WORD code, bool down) {
    INPUT input{}; input.type = INPUT_KEYBOARD; input.ki.wVk = code; input.ki.dwExtraInfo = sent_by_mod;
    input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP; SendInput(1, &input, sizeof(input));
}
void mouse(DWORD flags, LONG x = 0, LONG y = 0, DWORD data = 0) {
    INPUT input{}; input.type = INPUT_MOUSE; input.mi.dwFlags = flags; input.mi.dwExtraInfo = sent_by_mod;
    input.mi.dx = x; input.mi.dy = y; input.mi.mouseData = data; SendInput(1, &input, sizeof(input));
}
nlohmann::json pose_frames_json(const wuwa_pose_pair::Frames& frames) {
    return {{"runtime_frame",frames.runtime_frame},{"g_frame_count",frames.game_frame},{"thread",frames.thread}};
}
nlohmann::json recorded_pose_json(const wuwa_pose_pair::Pose& pose) {
    const bool valid=wuwa_pose_pair::finite(pose);
    return {{"valid",valid},{"position",valid?nlohmann::json(pose.position):nlohmann::json(nullptr)},
        {"rotation",valid?nlohmann::json(pose.rotation):nlohmann::json(nullptr)}};
}
template<class T> nlohmann::json pose_field_json(const wuwa_pose_pair::Field<T>& field) {
    return field.valid?nlohmann::json(field.value):nlohmann::json(nullptr);
}
nlohmann::json constructor_pose_json(const wuwa_pose_pair::Constructor& c) {
    const auto& a=c.input;const auto& b=c.output;
    nlohmann::json input{{"address",a.address},{"origin_0x0",pose_field_json(a.origin)},
        {"rotation_0x10",pose_field_json(a.rotation)},{"projection_0x50",pose_field_json(a.projection)},
        {"alternate_projection_0xb0",pose_field_json(a.alternate_projection)},
        {"alternate_flag_0xf0",pose_field_json(a.alternate_flag)},
        {"family_0xf8",pose_field_json(a.family)},{"state_0x100",pose_field_json(a.state)},
        {"pass_0x150",pose_field_json(a.pass)}};
    auto first=nlohmann::json::array(),second=nlohmann::json::array();
    for(size_t i=0;i<wuwa_pose_pair::matrix_offsets.size();++i) {
        first.push_back(pose_field_json(b.object_320[i]));second.push_back(pose_field_json(b.object_7e0[i]));
    }
    nlohmann::json output{{"view",b.address},{"family_0x0",pose_field_json(b.family)},
        {"state_0x8",pose_field_json(b.state)},{"pass_0xc90",pose_field_json(b.pass)},
        {"matrix_offsets",wuwa_pose_pair::matrix_offsets},
        {"matrix_object_0x320",std::move(first)},{"matrix_object_0x7e0",std::move(second)}};
    return {{"constructor_ordinal",c.ordinal},{"preceding_offset_call_ordinal",c.preceding_call_ordinal},
        {"offset_call_association_proven",false},{"destination",c.destination},
        {"begin_ms",c.begin_ms},{"end_ms",c.end_ms},{"input_frames",pose_frames_json(c.input_frames)},
        {"output_frames",pose_frames_json(c.output_frames)},{"layout_verified",c.layout_verified},
        {"finished",c.finished},{"result_matches_destination",c.result_matches_destination},{"valid",c.valid},
        {"input",std::move(input)},{"after_native_before_early_correction",std::move(output)}};
}
nlohmann::json pose_pair_json(const wuwa_pose_pair::Pair& pair, uint64_t now, bool emit_constructors) {
    nlohmann::json result{{"version",1},{"available",pair.available},{"valid",pair.valid},
        {"association","latest retained completed viewport draw; explicit CPU scope identity, not the current motion sample or GPU frame"},
        {"valid_scope","two completed stereo-offset calls in one CPU viewport draw; constructor completeness is separate"}};
    if (!pair.available) return result;
    result["recording_session"]=pair.scope.recording_session;
    result["viewport_draw_sequence"]=pair.scope.draw_sequence;
    result["parent_viewport_draw_sequence"]=pair.scope.parent_draw_sequence;
    result["draw_frames"]=pose_frames_json(pair.scope.frames);
    result["begin_ms"]=pair.scope.begin_ms;result["end_ms"]=pair.end_ms;
    result["age_ms"]=now>=pair.end_ms?nlohmann::json(now-pair.end_ms):nlohmann::json(nullptr);
    result["fresh"]=now>=pair.end_ms && now-pair.end_ms<=250;
    result["closed"]=pair.closed;result["recording_continued"]=pair.recording_continued;
    result["call_count"]=pair.call_count;result["stored_calls"]=pair.stored_calls;
    result["capacity"]=wuwa_pose_pair::call_capacity;result["eye_calls"]=pair.eye_calls;
    result["overflow"]=pair.overflow;result["missing_eye"]=pair.missing_eye;
    result["duplicate_eye"]=pair.duplicate_eye;result["invalid_eye"]=pair.invalid_eye;
    result["frame_mismatch"]=pair.frame_mismatch;result["invalid_pose"]=pair.invalid_pose;
    result["incomplete_call"]=pair.incomplete_call;
    result["call_ordinal_scope"]="non-full stereo-offset calls in this viewport draw";
    auto calls=nlohmann::json::array();
    for (size_t i=0;i<pair.stored_calls;++i) {
        const auto& c=pair.calls[i];
        calls.push_back({{"call_ordinal",c.ordinal},{"raw_index",c.raw_index},{"logical_eye",c.logical_eye},
            {"begin_ms",c.begin_ms},{"end_ms",c.end_ms},{"input_frames",pose_frames_json(c.input_frames)},
            {"after_pre_frames",pose_frames_json(c.after_pre_frames)},{"output_frames",pose_frames_json(c.output_frames)},
            {"input_game_pose",recorded_pose_json(c.input_game)},
            {"stereo_base",{{"observed",c.stereo_base_observed},{"callsite_rva",c.callsite_rva},
                {"action",wuwa_stereo_base_pose::action_name(static_cast<wuwa_stereo_base_pose::Action>(c.stereo_base_action))},
                {"reason",wuwa_stereo_base_pose::reason_name(static_cast<wuwa_stereo_base_pose::Reason>(c.stereo_base_reason))},
                {"source_call_ordinal",c.stereo_base_source_ordinal}}},
            {"after_pre_callbacks_pose",recorded_pose_json(c.after_pre_callbacks)},
            {"output_pose",recorded_pose_json(c.output)},
            {"has_after_pre",c.has_after_pre},{"finished",c.finished}});
    }
    result["calls"]=std::move(calls);
    auto constructors=nlohmann::json::array();
    if (emit_constructors) for(size_t i=0;i<pair.stored_constructors;++i)
        constructors.push_back(constructor_pose_json(pair.constructors[i]));
    result["constructor_count"]=pair.constructor_count;result["constructor_capacity"]=wuwa_pose_pair::constructor_capacity;
    result["stored_constructors"]=pair.stored_constructors;
    result["constructors_sampled"]=emit_constructors;
    result["constructor_sample_interval_ms"]=200;
    if (!emit_constructors) result["constructor_omission_reason"]="bounded serialization cadence";
    result["constructor_overflow"]=pair.constructor_overflow;result["constructors"]=std::move(constructors);
    return result;
}
}

bool WuWaControlsComponent::auto_cinema_active() const {
    return auto_cinema_presentation() != wuwa_auto_cinema::Presentation::none;
}
wuwa_auto_cinema::Presentation WuWaControlsComponent::auto_cinema_presentation() const {
    return m_cinema_presentation.load();
}
void WuWaControlsComponent::advance_auto_cinema(bool runtime_ready, bool story_ready, bool character_ready) {
    std::scoped_lock lock{m_cinema_mutex};
    // Apply expiry on a game-frame boundary, never independently between eye
    // getter calls. A fully stalled game thread holds its last presentation
    // until the next tick; that tick releases a stale producer before rendering.
    const auto now = GetTickCount64();
    if (!runtime_ready) m_cinema_lease.invalidate();
    m_cinema_presentation.store(m_cinema_lease.presentation(now));
    if (!story_ready) m_story_lease.invalidate();
    m_story_scene.store(m_story_lease.presentation(now) != wuwa_auto_cinema::Presentation::none);
    if (!character_ready) m_showroom_lease.invalidate();
    m_character_screen.store(m_showroom_lease.presentation(now) != wuwa_auto_cinema::Presentation::none);
    // The two pauses, fixed for this frame. The detector samples every 0.1 s: a skill sample
    // older than 0.6 s (detector stopped or faulted) no longer pauses anything.
    const auto plot_seen = m_plot_seen_ms.load(), skill_seen = m_skill_seen_ms.load();
    const bool plot = plot_seen && now - plot_seen < 1500, skill = skill_seen && now - skill_seen < 600;
    const bool pitch_paused = m_pitch_scenes->value() && (plot || skill), diorama_paused = m_diorama_skills->value() && skill;
    // One line per change, only for players using the feature: the session summary and a
    // report's log show the pauses working (or not) without a debugger.
    if (m_frame_pitch_paused.exchange(pitch_paused) != pitch_paused && VR::get()->is_decoupled_pitch_enabled()) {
        spdlog::info("[WuWa] Decoupled pitch: {}", pitch_paused ? (skill ? "game camera tilt (ultimate)" : "game camera tilt (story)") : "back on");
    }
    if (m_frame_diorama_paused.exchange(diorama_paused) != diorama_paused && VR::get()->is_diorama_enabled()) {
        spdlog::info("[WuWa] Diorama: {}", diorama_paused ? "normal view (ultimate)" : "back on");
    }
    // Whatever changed the full VR layout (the HUD page, a story scene, a step's
    // setting), the game's UI scaler keeps the old size until a layout refresh.
    // The stereo screen and mono theatre refresh on their own way back.
    const int8_t layout = VR::get()->is_wuwa_ui_window_size_active() ? 1 : 0;
    if (m_layout_seen >= 0 && layout != m_layout_seen && !VR::get()->is_using_2d_screen() && !VR::get()->is_using_mono_theatre())
        m_hud_aspect_request.set("true");
    m_layout_seen = layout;
}
std::string WuWaControlsComponent::auto_cinema_status() const {
    std::scoped_lock lock{m_cinema_mutex};
    const auto now = GetTickCount64();
    const auto state = m_cinema_presentation.load() != wuwa_auto_cinema::Presentation::none && !m_cinema_lease.active(now) ?
        N_("Automatic lease expired; restoration waits for the next game tick") : m_cinema_lease.state(now);
    return wuwa_l10n::translate(state) + ". " + m_cinema_signal +
        " [detection " + std::to_string(static_cast<int>(std::round(m_cinema_detection_ms))) + " ms]";
}
// The comfort script answers "done" or "unavailable" (no game camera library or camera yet).
std::string WuWaControlsComponent::level_status() const {
    const auto status = m_level_status.get();
    if (status == "done") return wuwa_l10n::translate(N_("The game camera is level now."));
    if (status == "unavailable") return wuwa_l10n::translate(N_("The game camera could not be levelled here. Try again in the world."));
    return {};
}
bool WuWaControlsComponent::wants_camera_detect() const {
    const auto vr = VR::get();
    return (m_pitch_scenes->value() && vr->is_decoupled_pitch_enabled()) || (m_diorama_skills->value() && vr->is_diorama_enabled());
}
void WuWaControlsComponent::reset_auto_cinema() {
    std::scoped_lock lock{m_cinema_mutex};
    // Keeps the producer generation: the story-scene detector may be running.
    m_cinema_lease.clear();
    m_picture_seen_ms = 0;
    m_cinema_presentation.store(wuwa_auto_cinema::Presentation::none);
    m_cinema_signal = "Detector has not reported";
    m_cinema_detection_ms = 0;
}
void WuWaControlsComponent::override_auto_cinema() {
    std::scoped_lock lock{m_cinema_mutex};
    m_cinema_lease.manual();
    m_cinema_presentation.store(wuwa_auto_cinema::Presentation::none);
}
std::string WuWaControlsComponent::CinemaValue::get() const {
    if (kind == 1) return "lease-v5";
    if (kind == 2) return owner.auto_cinema_status();
    if (kind == 3) return VR::get()->is_using_mono_theatre() ? "true" : "false";
    // v2 (test 3i): explicit "on" / "off" as well as "toggle", for the view cycle.
    if (kind == 4 || kind == 5) return "effective-v2";
    if (kind == 6) return VR::get()->is_using_2d_screen() ? "true" : "false";
    if (kind == 7) return VR::get()->wants_story_scene_layout() ? "true" : "false";
    if (kind == 8) return VR::get()->wants_character_screen_layout() ? "true" : "false";
    if (kind == 9) return owner.wants_camera_detect() ? "true" : "false";
    std::scoped_lock lock{owner.m_cinema_mutex};
    return std::to_string(owner.m_cinema_lease.generation());
}
void WuWaControlsComponent::CinemaValue::set(const std::string& text) {
    if (kind == 4 || kind == 5) {
        const auto mono = kind == 4;
        const auto now = mono ? VR::get()->is_using_mono_theatre() : VR::get()->is_using_2d_screen();
        const auto want = text == "toggle" ? !now : text == "on" ? true : text == "off" ? false : now;
        if (text != "toggle" && text != "on" && text != "off") return;
        if (mono) VR::get()->set_mono_theatre_manually(want);
        else VR::get()->set_stereo_screen_manually(want);
        return;
    }
    if (kind > 1 || text.size() > 512) return;
    try {
        if (kind == 0) {
            std::scoped_lock lock{owner.m_cinema_mutex};
            if (text == "start") owner.m_cinema_lease.start();
            else if (text.starts_with("stop:")) {
                size_t consumed{};
                const auto generation = std::stoull(text.substr(5), &consumed);
                if (consumed == text.size() - 5) owner.m_cinema_lease.stop(generation);
            }
            return;
        }
        const auto sample = nlohmann::json::parse(text);
        if (!sample.is_object() || sample.value("version", 0) != 1) return;
        const auto token = sample.value("generation", std::string{});
        if (token.empty() || token.size() > 20 || token.find_first_not_of("0123456789") != std::string::npos) return;
        const auto generation = std::stoull(token);
        const auto world = sample.value("world", std::string{});
        const auto active = sample.value("active", -1), hold = sample.value("hold", -1), known = sample.value("known", -1);
        const auto detail = sample.value("detail", std::string{});
        const auto elapsed = sample.value("elapsed_ms", 0.0);
        if (world.empty() || world.size() > 32 || world.find_first_not_of("0123456789") != std::string::npos ||
            active < 0 || active > wuwa_auto_cinema::all_bits || hold < 0 || hold > wuwa_auto_cinema::all_bits ||
            known < 0 || known > wuwa_auto_cinema::all_bits ||
            detail.size() > 240 || !std::isfinite(elapsed) || elapsed < 0 || elapsed > 50) return;
        std::scoped_lock lock{owner.m_cinema_mutex};
        const bool cinema = VR::get()->is_auto_cinema_enabled(), story = VR::get()->wants_story_scene_layout();
        const bool character = VR::get()->wants_character_screen_layout(), camera = owner.wants_camera_detect();
        // The cinema lease's generation fences old producers for all three leases.
        if ((!cinema && !story && !character && !camera) || generation != owner.m_cinema_lease.generation()) return;
        const auto now = GetTickCount64();
        // The plot flag alone, for the story camera nudge and the decoupled pitch pause.
        if (known & wuwa_auto_cinema::plot) owner.m_plot_seen_ms.store((active & wuwa_auto_cinema::plot) ? now : 0);
        // The game's skill camera, for the decoupled pitch and diorama pauses.
        if (known & wuwa_auto_cinema::skill) owner.m_skill_seen_ms.store((active & wuwa_auto_cinema::skill) ? now : 0);
        else owner.m_skill_seen_ms.store(0);
        bool accepted = false;
        const wuwa_auto_cinema::Bits bits{static_cast<uint8_t>(active), static_cast<uint8_t>(hold), static_cast<uint8_t>(known)};
        if (cinema) {
            const auto c = wuwa_auto_cinema::cinema_bits(bits);
            if (c.active & wuwa_auto_cinema::picture) owner.m_picture_seen_ms = now;
            const bool picture_recent = owner.m_picture_seen_ms && now - owner.m_picture_seen_ms < 1200;
            const auto presentation = wuwa_auto_cinema::choose(c, owner.m_cinema_lease.seen_sources(), picture_recent,
                VR::get()->auto_story_presentation(), VR::get()->auto_picture_presentation());
            accepted = owner.m_cinema_lease.sample(generation, world, c.active, c.hold, c.known, presentation, now);
        }
        if (story) {
            // Any presentation marks the scene; only the layout reads this lease.
            const auto b = wuwa_auto_cinema::story_bits(bits);
            if (!owner.m_story_lease.generation()) owner.m_story_lease.start();
            accepted = owner.m_story_lease.sample(owner.m_story_lease.generation(), world, b.active, b.hold, b.known,
                wuwa_auto_cinema::Presentation::stereo_screen, now) || accepted;
        }
        if (character) {
            // As the story lease: any presentation marks the screen; only the layout reads it.
            const auto b = wuwa_auto_cinema::showroom_bits(bits);
            if (!owner.m_showroom_lease.generation()) owner.m_showroom_lease.start();
            accepted = owner.m_showroom_lease.sample(owner.m_showroom_lease.generation(), world, b.active, b.hold, b.known,
                wuwa_auto_cinema::Presentation::stereo_screen, now) || accepted;
        }
        if (accepted) {
            owner.m_cinema_signal = detail;
            owner.m_cinema_detection_ms = elapsed;
        }
    } catch (const std::exception&) { /* malformed or obsolete producer: expire naturally */ }
}

std::string WuWaControlsComponent::StoryValue::get() const {
    if (kind == 0) {
        // The menu's reset reads as Home held for a moment (the script resets on the press).
        const auto reset = owner.m_story_reset_ms.load();
        if (reset && GetTickCount64() - reset < 400) return "2";
        // Read only while the game has focus and UEVR is closed; the keys still reach the game.
        // The VR key + E / Q (keyboard shortcuts) in the game camera: nearer / back, both together reset.
        if (owner.m_camera->value() == 0) {
            std::scoped_lock lock{owner.m_kb_mutex};
            const auto held = owner.m_kb.vr_held() ? owner.m_kb.chords() : 0u;
            const bool up = (held & wuwa_keyboard::State::up_bit) != 0, down = (held & wuwa_keyboard::State::down_bit) != 0;
            if (up && down) return "2";
            if (up || down) return up ? "1" : "-1";
        }
        if (!game_focused()) return "0";
        if (GetAsyncKeyState(VK_HOME) & 0x8000) return "2";
        const bool nearer = (GetAsyncKeyState(VK_PRIOR) & 0x8000) != 0, back = (GetAsyncKeyState(VK_NEXT) & 0x8000) != 0;
        return nearer == back ? "0" : nearer ? "1" : "-1";
    }
    if (kind == 1) {
        // The detector samples ten times a second; a second and a half without one is no plot.
        const auto seen = owner.m_plot_seen_ms.load();
        return seen && GetTickCount64() - seen < 1500 ? "true" : "false";
    }
    std::scoped_lock lock{mutex};
    return now_text;
}

WuWaControlsComponent::WuWaControlsComponent() {
    m_options = {*m_language, *m_enabled, *m_keep_camera, *m_keep_mouse, *m_sync_eye_lod, *m_sync_eye_shadows, *m_flat_detail_distance, *m_steady_objects, *m_refill_far_lighting, *m_ambient_occlusion, *m_ambient_occlusion_default, *m_terrain_detail, *m_hide_cutscene_bars, m_suppress_npc_rim, *m_recenter_position, *m_camera, *m_mesh, *m_mouse, *m_auto_mouse, *m_warn_hidden_ui, m_adjust, *m_walk, *m_fixed_distance,
        *m_fixed_height, *m_free_speed, *m_free_turn, *m_free_style, *m_drone_response, *m_plane_speed,
        *m_flight_roll, *m_acro_throttle, *m_acro_rate, *m_acro_yaw_rate, *m_acro_expo,
        *m_acro_thrust, *m_acro_drag, *m_acro_tilt, *m_acro_invert_pitch,
        *m_free_collision, *m_collision_complex, *m_collision_radius, *m_fp_forward, *m_fp_right, *m_fp_up,
        *m_fp_animation, *m_fp_motion, *m_fp_motion_before, *m_fp_look, *m_fp_smooth, *m_fp_blend_time, *m_fp_late, *m_fp_horizon, *m_cards, *m_pin_card, *m_card_width,
        *m_card_below, *m_card_place, *m_card_distance, *m_kb_vr_key, *m_kb_flight, *m_free_mouse, *m_kb_tips_shown, m_keyboard_value, *m_view_hints, *m_view_hints_shown, *m_near_hint_shown, *m_run_auto, *m_tips_shown, *m_setup_version, m_card, m_first_person_camera, m_focus, m_clock, m_recording, m_native_menu, m_hud_aspect_request, m_hud_aspect_status, *m_lens_match, *m_lens_nearest, *m_stereo_dof, *m_stereo_dof_source, *m_stereo_dof_strength, *m_stereo_dof_strength_vr, *m_lens_follow, *m_show_step_card, *m_stereo_effects, *m_lens_subject, m_lens_status, *m_story_nudge, *m_story_nudge_keep, *m_story_hint, *m_story_hint_shown, m_story_keys, m_story_scene_value, m_story_nudge_now, *m_closeup_near_clip, m_near_clip_now, *m_hide_near, *m_near_hint, m_near_seen,
        m_playstation_state, m_playstation_status,
        m_cinema_producer, m_cinema_sample, m_cinema_status, m_effective_mono, m_toggle_mono, m_toggle_screen, m_effective_screen, m_scene_detect, m_character_detect, m_camera_detect,
        *m_pitch_scenes, *m_diorama_skills, m_level_request, m_level_status,
        *m_video_fps, *m_video_width, *m_video_telemetry, *m_video_scene, *m_video_sound, *m_video_microphone, *m_video_mic_volume, *m_video_sound_files, *m_video_style, *m_showcase_pitch, *m_video_slow_stop, *m_video_slow_fps, *m_video_slow_seconds, *m_steady_desktop, *m_steady_desktop_seconds, *m_desktop_hud,
        *m_privacy, *m_privacy_profile, m_id_texts, m_id_text_class, m_id_hidden};
    const auto make_places = [this](auto& places, const auto& shortcuts, const std::vector<std::string>& names) {
        for (size_t i = 0; i < places.size(); ++i) {
            places[i] = ModCombo::create(shortcuts[i].key, names, shortcuts[i].standard);
            m_options.push_back(*places[i]);
        }
    };
    std::vector<std::string> letters;
    for (const char c : wuwa_shortcut_keys::keys) letters.emplace_back(1, c);
    make_places(m_pad_places, wuwa_shortcut_keys::pad, {wuwa_shortcut_keys::buttons.begin(), wuwa_shortcut_keys::buttons.end()});
    make_places(m_key_places, wuwa_shortcut_keys::keyboard, letters);
    m_options.push_back(m_pad_map);
}

WuWaControlsComponent::~WuWaControlsComponent() {
    // Not logged: the logger may already be gone at process exit.
    (void)wuwa_cursor_clip::update(m_mouse_clip, false, nullptr);
    wuwa_ps_hid::release_on_process_exit(m_playstation,
        wuwa_lgui_probe::detail::process_exiting.load(std::memory_order_relaxed));
}

void WuWaControlsComponent::on_config_load(const utility::Config& cfg, bool set_defaults) {
    reset_auto_cinema();
    ModComponent::on_config_load(cfg,set_defaults);
    // Before test 3d privacy was a single toggle; someone who had it on keeps it on.
    if (!set_defaults && !cfg.get("WuWaPrivacy_Mode") && cfg.get<bool>("WuWaPrivacy_Enabled").value_or(false))
        m_privacy->value()=2;
    // 1.2.2 turns ambient occlusion on by default. A config saved before then
    // says off only because that was the default, so switch it on; the marker
    // is saved with the config, and a later choice to turn it off stays. Read
    // the marker from the file, not memory: startup loads the config twice
    // (test 9, 14 Oct), and the second load would restore the old off.
    if (!set_defaults && cfg.get<int32_t>("WuWaStereo_AmbientOcclusionDefault").value_or(0) < 1) {
        if (!m_ambient_occlusion->value()) spdlog::info("[WuWa] Ambient occlusion: on, the new default (once, for configs from before 1.2.2)");
        m_ambient_occlusion->value() = true;
        m_ambient_occlusion_default->value() = 1;
    }
    if (wuwa_test::is_wuwa())
        wuwa_l10n::request(m_language->value(), Framework::get_persistent_dir("wuwa-languages"));
    if (!wuwa_test::is_wuwa() || set_defaults || !m_recovery.launch().empty()) return;
    auto launch=cfg.get_key_values();
    // Settings only: live status and request values (auto cinema, PlayStation state, the
    // controls card...) save nothing, and their text failed valid_value_like, so every
    // "Restore controls from this launch" and its Undo threw.
    for (IModValue& value : m_options) {
        utility::Config saved;
        value.config_save(saved);
        if (saved.get(value.get_config_name())) launch[value.get_config_name()]=value.get();
        else launch.erase(value.get_config_name());
    }
    m_recovery.remember_launch(launch);
    try {
        const auto supplied = wuwa_settings_file::open<utility::Config>(Framework::get_persistent_dir("wuwa-profile-defaults.txt"),
            wuwa_settings_file::Backup::ignore);
        if (supplied.get("WuWaProfileDefaultsVersion")==std::optional<std::string>{"1"})
        {
            const auto values = supplied.get_key_values();
            m_recovery.supplied(values);
            m_shipped = wuwa_shipped::Values{values.begin(), values.end()};
        }
    } catch (const std::exception& e) { spdlog::warn("[WuWaControls] Profile reset unavailable: {}",e.what()); }
}

void WuWaControlsComponent::on_config_save(utility::Config& cfg) {
    ModComponent::on_config_save(cfg);
    // While a test plan holds the camera, the player's own one is saved, never the freecam (WuWaAutoSave.hpp).
    const std::string key{m_camera->get_config_name()};
    if (const auto own = wuwa_auto_save::temporary().own(key, m_camera->get())) {
        if (*own == "2") wuwa_auto_save::temporary().change_own(key, std::to_string(m_camera_before_free));
        return;
    }
    if (m_camera->value() != 2) m_camera_before_free = m_camera->value();
    else cfg.set<int32_t>(m_camera->get_config_name(), m_camera_before_free);
}

wuwa_controls::Settings WuWaControlsComponent::control_settings() const {
    wuwa_controls::Settings result;
    for (const auto& [key,unused] : m_recovery.launch())
        if (const auto value=VR::get()->get_value(key)) result[key]=value->get();
    for (const auto& [key,unused] : m_recovery.supplied())
        if (const auto value=VR::get()->get_value(key)) result[key]=value->get();
    return result;
}

void WuWaControlsComponent::apply_control_settings(const wuwa_controls::Settings& settings) {
    // Validate the entire bounded, scoped set before changing any live option.
    for (const auto& [key,text] : settings) {
        if (!wuwa_controls::recoverable(key)) continue;
        const auto value=VR::get()->get_value(key);
        if (!value) continue;
        if (!wuwa_controls::valid_value_like(value->get(),text))
            throw std::runtime_error("Invalid profile value: "+key);
    }
    for (const auto& [key,text] : settings)
        if (wuwa_controls::recoverable(key))
            if (const auto value=VR::get()->get_value(key)) value->set(text);
    m_adjust.value()=false;
    release_input(); m_input_armed=false;
    std::scoped_lock lock{m_bridge_mutex};
    m_mouse_state={}; m_recenter_pending=m_screenshot_pending=false;
}

void WuWaControlsComponent::on_draw_language() {
    const auto options=wuwa_l10n::languages();
    const auto selected=wuwa_l10n::language();
    const auto found=std::find_if(options.begin(),options.end(),[&](const auto& x){return x.id==selected;});
    const std::string preview=found==options.end() ? "English" : found->name+" ("+found->id+")";
    // Always-readable label provides a recovery path after an accidental choice.
    if(ImGui::BeginCombo("Language / WuWa",preview.c_str())) {
        for(const auto& option:options) {
            const std::string name=option.name+" ("+option.id+")";
            if(ImGui::Selectable(name.c_str(),option.id==selected)) {
                m_language->value()=option.id;
                wuwa_l10n::request(option.id,Framework::get_persistent_dir("wuwa-languages"));
            }
        }
        ImGui::EndCombo();
    }
    wuwa_ui::TextWrapped("WuWa controls and shortcut pages only. Base UEVR, game text and some technical help remain English. Translations are community-editable drafts.");
    if(wuwa_ui::TreeNode("Edit translations")) {
        wuwa_ui::TextWrapped("Edit the UTF-8 JSON files in your game profile's wuwa-languages folder. Missing entries fall back to English. Reload applies changes without restarting the game.");
        if(wuwa_ui::Button("Reload language files"))
            wuwa_l10n::request(m_language->value(),Framework::get_persistent_dir("wuwa-languages"),true);
        const auto state=wuwa_l10n::status();
        if(!state.empty()) wuwa_ui::TextWrapped("%s",state.c_str());
        ImGui::TreePop();
    }
}

void WuWaControlsComponent::on_draw_recovery() {
    if (m_adjust.value() || mode_warning_active()) {
        wuwa_ui::TextColored(ImVec4{1.0f,0.77f,0.24f,1.0f},"HUD / mouse mode is ON: gameplay buttons are redirected");
        if (wuwa_ui::Button("Exit mouse mode now")) {
            m_adjust.value()=false; m_auto_mouse->value()=false;
            release_input(); m_input_armed=false;
        }
        wuwa_ui::TextWrapped("L3 + LB exits manual adjustment. Release all controls afterwards.");
    }
    if (!VR::get()->is_gui_enabled()) {
        wuwa_ui::TextColored(ImVec4{1.0f,0.25f,0.25f,1.0f},"GAME UI IS HIDDEN - menus are hidden too");
        if (wuwa_ui::Button("Show game UI now"))
            if (const auto value=VR::get()->get_value("VR_EnableGUI")) value->set("true");
    }
    if (wuwa_ui::Button("Reset HUD aspect")) {
        m_hud_aspect_status.set("Refresh queued; requires the supplied Comfort script.");
        m_hud_aspect_request.set("true");
    }
    wuwa_ui::TextWrapped("Requests a HUD layout refresh without opening ESC. If this game version is unsupported, the status explains why; saved HUD size and position stay unchanged.");
    // A plain summary; the script logs the technical status in full ("WuWaHud: ...").
    if (const char* summary = wuwa_status_text::hud_refresh(m_hud_aspect_status.get()); *summary)
        wuwa_ui::TextWrapped("%s", wuwa_l10n::translate(summary).c_str());
    if (wuwa_ui::TreeNode("Restore profile settings")) {
        wuwa_ui::TextWrapped("Restore this build's supplied controls, first-person/freecam settings, camera scale, aiming and HUD layout. Rendering and runtime selection are preserved. Temporary HUD/mouse mode is always turned off. You can undo the reset below.");
        const auto reset=[&](const wuwa_controls::Settings& settings,const char* message) {
            const auto before=control_settings();
            try {
                apply_control_settings(settings); m_recovery.remember_before_reset(before); m_recovery_status=message;
            } catch (const std::exception& e) { m_recovery_status=e.what(); }
        };
        ImGui::BeginDisabled(m_recovery.supplied().empty());
        if (wuwa_ui::Button("Restore supplied profile controls")) reset(m_recovery.supplied(),"Supplied profile restored. Release all controls before continuing.");
        ImGui::EndDisabled();
        if (m_recovery.supplied().empty()) wuwa_ui::TextWrapped("This older profile has no supplied-defaults file. Reset this build in the launcher while the game is closed, or use this launch's settings below.");
        ImGui::BeginDisabled(m_recovery.launch().empty());
        if (wuwa_ui::Button("Restore controls from this launch")) reset(m_recovery.launch(),"Launch settings restored. Release all controls before continuing.");
        ImGui::EndDisabled();
        ImGui::BeginDisabled(!m_recovery.can_undo());
        if (wuwa_ui::Button("Undo last controls reset")) {
            try { apply_control_settings(m_recovery.undo()); m_recovery.finish_undo(); m_recovery_status="Settings from before the reset restored; mouse mode remains off."; }
            catch (const std::exception& e) { m_recovery_status=e.what(); }
        }
        ImGui::EndDisabled();
        wuwa_ui::TextWrapped("Launch settings include any custom settings saved before starting this game. Supplied profile controls are the build's original choices, not UEVR factory defaults.");
        if (!m_recovery_status.empty()) wuwa_ui::TextWrapped("%s",m_recovery_status.c_str());
        ImGui::TreePop();
    }
}

bool WuWaControlsComponent::game_focused() {
    return wuwa_test::is_wuwa() && g_framework->get_window() != nullptr &&
        GetForegroundWindow() == g_framework->get_window() && !g_framework->is_drawing_ui();
}

bool WuWaControlsComponent::pad_focused() {
    if (!wuwa_test::is_wuwa()) return false;
    const auto window = g_framework->get_window();
    const auto vr = VR::get();
    const auto runtime = vr->get_runtime();
    const bool headset = vr->is_hmd_active() && runtime != nullptr &&
        (!runtime->is_openxr() || vr->get_openxr_runtime()->session_state == XR_SESSION_STATE_FOCUSED);
    return wuwa_pad_focus::allowed({window != nullptr, GetForegroundWindow() == window,
        window != nullptr && IsIconic(window) != FALSE, g_framework->is_drawing_ui(), headset});
}

void WuWaControlsComponent::on_draw_shortcuts() {
    wuwa_ui::draw(*m_enabled,"Enable WuWa controller shortcuts");
    wuwa_ui::draw(*m_mouse,"Enable controller mouse shortcuts");
    wuwa_ui::TextWrapped("Close UEVR before using these shortcuts. L3/R3 mean clicking the sticks; View is the two-squares button and Menu is the three-lines button.");
    wuwa_ui::TextWrapped("PlayStation: L1/R1 = LB/RB, L2/R2 = LT/RT, Cross/Circle/Square/Triangle = A/B/X/Y, Share/Create = View, Options = Menu.");
    wuwa_ui::TextWrapped("%s", m_playstation_status.get().c_str());
    wuwa_ui::TextWrapped("Direct PlayStation shortcuts are experimental. The game still receives their buttons. Steam Input is preferred when available; release all controls after changing input sources.");
    if (ImGui::BeginTable("Everyday controller shortcuts", 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        wuwa_ui::TableSetupColumn("Buttons", ImGuiTableColumnFlags_WidthFixed, 140.0f);
        wuwa_ui::TableSetupColumn("Action");
        for (const auto& row : std::array<std::array<const char*,2>,16>{{
            {{N_("L3 + R3"), N_("Open / close the WuWa VR menu")}},
            {{N_("L3 + B"), N_("Show / hide game HUD and menus")}},
            {{N_("L3 + A"), N_("Recenter headset / portal")}},
            {{N_("L3 + LT / F7"), N_("Portal on / off")}},
            {{N_("L3 + RT"), N_("Diorama on / off")}},
            {{N_("LT + RT, then click R3"), N_("Full VR / stereo screen (click again to switch back)")}},
            {{N_("LT + RT, then hold R3"), N_("Mono theatre on / off (hold 0.8 s)")}},
            {{N_("LT + RT, then click L3"), N_("Blur (depth of field) on / off")}},
            {{N_("LT + RT, then hold L3"), N_("Stereo screen on / off (hold 0.8 s)")}},
            {{N_("LT + RT, then Y"), N_("Hide characters at your eyes on / off")}},
            {{N_("L3 + Menu"), N_("Keep the controls card open")}},
            {{N_("L3 + LB, release"), N_("Toggle HUD / mouse adjustment")}},
            {{N_("L3 + View"), N_("First person on / off")}},
            {{N_("Double R3"), N_("Freecam on / off")}},
            {{N_("L3 + RB"), N_("Game / fixed camera")}},
            {{N_("L3 + Y / X"), N_("Story shots: camera nearer / back (L3 + Y + X resets; keyboard Page Up / Page Down / Home)")}},
        }}) {
            ImGui::TableNextRow(); ImGui::TableNextColumn(); wuwa_ui::TextUnformatted(row[0]);
            ImGui::TableNextColumn(); wuwa_ui::TextWrapped("%s", row[1]);
        }
        ImGui::EndTable();
    }
    if (wuwa_ui::TreeNode("How to use view toggles")) {
        if (const auto now = wuwa_shortcut_keys::in_use(); wuwa_shortcut_keys::button_now(now, 4) == 4 && wuwa_shortcut_keys::button_now(now, 5) == 5)
            wuwa_ui::TextWrapped("Hold L3, then fully squeeze LT for the portal or RT for diorama. Keep the other trigger released; release all controls before repeating. Close UEVR and game menus and leave HUD/mouse adjustment first. Physical gamepad passthrough bypasses these shortcuts.");
        wuwa_ui::TextWrapped("Fully hold both triggers first. R3: click to switch between full VR and the stereo screen, hold 0.8 seconds for mono theatre (hold again to go back); with the triggers still held you can click or hold R3 again. L3: click to turn blur on or off, hold 0.8 seconds for the stereo screen; release all controls before repeating an L3 shortcut. Available during dialogue; close UEVR and leave HUD/mouse adjustment first.");
        wuwa_ui::TextWrapped("Mono preserves your saved stereo-screen choice; screen off exits both screen modes. Neither changes portal or normal world scale. Manual toggles take priority over automatic cinema for the current scene.");
        wuwa_ui::TextWrapped("Diorama uses a temporary miniature scale (Diorama scale on the WuWa VR menu's Camera page, 10x by default) with Native Stereo, with the portal on or off. Turning it off returns to your normal saved scale, including deliberate scale edits. It starts off each launch, settings reload and runtime reinitialization. Head movement is magnified; L3 + A recenters.");
        ImGui::TreePop();
    }
    if (wuwa_ui::TreeNode("Keyboard and mouse")) {
        wuwa_ui::TextWrapped("Hold the VR key and press a key, as L3 + a button on a controller. Hold it for half a second to see "
            "the keyboard card. The VR key and the keys it uses never reach the game.");
        wuwa_ui::draw(*m_kb_vr_key,"VR key");
        wuwa_ui::draw(*m_kb_flight,"Keys fly the freecam");
        wuwa_ui::draw(*m_free_mouse,"Freecam mouse look speed");
        if (ImGui::BeginTable("Keyboard shortcuts", 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            const auto shortcuts = wuwa_shortcut_keys::in_use();
            wuwa_ui::TableSetupColumn("VR key +", ImGuiTableColumnFlags_WidthFixed, 140.0f);
            wuwa_ui::TableSetupColumn("Action");
            for (const auto& row : std::array<std::array<const char*,2>,18>{{
                {{"1", N_("Full VR / stereo screen")}}, {{"2", N_("Mono theatre")}}, {{"3", N_("Portal window")}},
                {{"4", N_("Diorama (10\xC3\x97)")}}, {{"B", N_("Blur (depth of field)")}},
                {{"N", N_("Hide characters at your eyes")}}, {{"H", N_("Show / hide game UI")}}, {{"R", N_("Recenter view")}},
                {{"P", N_("Screenshot")}}, {{"F", N_("First person")}}, {{"T", N_("Game / fixed camera")}}, {{"C", N_("Freecam")}},
                {{"G", N_("First person: full animation")}}, {{"E / Q", N_("Camera up / down")}},
                {{N_("Wheel"), N_("Fixed camera closer / farther")}}, {{"M", N_("HUD / mouse mode")}},
                {{"K", N_("Keep this card open")}}, {{N_("Insert"), N_("WuWa VR menu")}},
            }}) {
                // Letters and digits as printed, the one the shortcut has now; the named keys translated.
                const std::string_view keys{row[0]};
                const char now[]{keys.size() == 1 ? wuwa_shortcut_keys::key_now(shortcuts, keys[0]) : '\0', '\0'};
                ImGui::TableNextRow(); ImGui::TableNextColumn();
                if (keys == "Wheel" || keys == "Insert") wuwa_ui::TextUnformatted(row[0]); else ImGui::TextUnformatted(keys.size() == 1 ? now : row[0]);
                ImGui::TableNextColumn(); wuwa_ui::TextWrapped("%s", row[1]);
            }
            ImGui::EndTable();
        }
        wuwa_ui::TextWrapped("Freecam: W A S D move, the mouse looks, Space / Ctrl rise and sink, Shift speeds up (twice: turbo).");
        ImGui::TreePop();
    }
    wuwa_ui::draw(*m_cards,"Controls cards (hold L3, or LT + RT)");
    wuwa_ui::draw(*m_pin_card,"Keep the controls card open");
    wuwa_ui::draw(*m_card_width,"Card width (meters)");
    wuwa_ui::draw(*m_card_place,"Card place");
    wuwa_ui::draw(*m_card_below,"Card height");
    wuwa_ui::draw(*m_card_distance,"Card distance");
    wuwa_ui::draw(*m_view_hints,"View hints");
    wuwa_ui::TextWrapped("Hold L3, or both triggers, for half a second: a card rises under your view and lights each button as you use it. Let go and it sinks away. L3 + Menu keeps it open. Close UEVR settings to see it; it is absent from the game's flat spectator view.");
    if (FrameworkConfig::get()->is_always_show_cursor())
        wuwa_ui::TextWrapped("The card is blocked by FrameworkConfig > Always Show Cursor. Turn that off to display it.");
    if (wuwa_ui::TreeNode("All shortcut contexts")) {
        for (const auto& row : sheet) { wuwa_ui::TextUnformatted(row[0]); wuwa_ui::TextUnformatted(row[1]); }
        ImGui::TreePop();
    }
}

void WuWaControlsComponent::on_draw_experiments() {
        if (wuwa_ui::TreeNode("Record camera and Xbox diagnostics")) {
            if (wuwa_ui::Button("Start motion sidecar (5 minutes max)")) {
                try { wuwa_motion::start(Framework::get_persistent_dir(),300); }
                catch (const std::exception& e) { spdlog::warn("[WuWaMotion] {}",e.what()); }
            }
            ImGui::SameLine();
            if (wuwa_ui::Button("Stop motion sidecar")) wuwa_motion::stop();
            const auto state=wuwa_motion::status();
            wuwa_ui::Text("%s: %u samples",state["active"].get<bool>()?"Recording":"Stopped",state["rows"].get<uint32_t>());
            wuwa_ui::TextWrapped("%s",state["path"].get<std::string>().c_str());
            wuwa_ui::TextWrapped("Local controller and camera data only, about 30 samples/sec. The clean-video recorder starts this automatically. It never presses buttons. Video/sidecar alignment uses timestamps, not a claim of GPU-frame synchronization.");
            ImGui::TreePop();
        }
        wuwa_ui::draw(*m_free_collision,"Freecam collision (experimental)");
        if (m_free_collision->value()) {
            wuwa_ui::draw(*m_collision_radius,"Camera collision radius (game units)");
            wuwa_ui::draw(*m_collision_complex,"Trace mesh triangles when supported");
            wuwa_ui::TextWrapped("Sweeps the camera against surfaces that block the game's Visibility trace. Slides along contact surfaces. Unsupported queries hold movement and report a reason below. Physical headset leaning is not constrained. Starts off; world geometry still needs live verification.");
        }
        if (wuwa_ui::TreeNode("Legacy stereo comparison bench (60-second tests)")) {
            wuwa_ui::TextWrapped("These old comparison tests are separate from the normal far-object repair. Some deliberately invert or duplicate eye data; they are not recommended player settings.");
            // Diagnostic windows for the far-foliage freeze in one eye. Each button opens a
            // 60 s window that expires by itself; nothing is saved to the profile. Verdicts
            // go to the log with the active mode so the session can be read back afterwards.
            static constexpr std::array<const char*, 3> labels{
                "Swap the two eye states",
                "Both eyes use the right eye's state (views[0])",
                "Both eyes use the left eye's state (views[1])"};
            const bool busy = wuwa_shadow::test_active() || wuwa_stereo_order::active(GetTickCount64());
            const bool can_start = wuwa_shadow::ready() && !wuwa_shadow::faulted.load() && !busy &&
                !wuwa_shadow::state_swap_active() && !wuwa_shadow::target_swap_active() && !wuwa_shadow::construct_active();
            ImGui::BeginDisabled(!can_start);
            for (int i = 0; i < static_cast<int>(labels.size()); ++i) {
                if (wuwa_ui::Button(labels[i])) {
                    wuwa_shadow::set_state_swap(60, i);
                    spdlog::info("[WuWaBench] start mode={} (menu)", wuwa_shadow::swap_mode_names[i]);
                }
            }
            static constexpr std::array<const char*, 4> construct_labels{
                "Construct left view as primary (pass 2)",
                "Construct left view as primary, family hidden",
                "Construct left view with family hidden",
                "Construct left view with eye index 0"};
            for (int i = 0; i < 4; ++i) {
                if (wuwa_ui::Button(construct_labels[i])) {
                    wuwa_shadow::set_construct(60, i + 1);
                    spdlog::info("[WuWaBench] start construct mode={} (menu)", wuwa_shadow::construct_mode_names[i + 1]);
                }
            }
            if (wuwa_ui::Button("Sync left eye LOD to right eye (fix candidate)")) {
                wuwa_shadow::set_lod_sync(60);
                spdlog::info("[WuWaBench] start lod_sync (menu)");
            }
            if (wuwa_ui::Button("Build left view like the first eye (K5)")) {
                if (wuwa_second_eye::set_window(60)) spdlog::info("[WuWaBench] start second_eye (menu)");
            }
            if (wuwa_ui::Button("Swap the eyes' poses and projections (stereo looks inverted)")) {
                wuwa_shadow::set_eye_swap(60);
                spdlog::info("[WuWaBench] start eye_swap (menu)");
            }
            if (wuwa_ui::Button("Swap the eyes' render targets (stereo looks inverted)")) {
                wuwa_shadow::set_target_swap(60);
                spdlog::info("[WuWaBench] start target_swap (menu)");
            }
            ImGui::EndDisabled();
            const bool target_active = wuwa_shadow::target_swap_active() || wuwa_shadow::construct_active() != 0 ||
                wuwa_shadow::eye_swap_active();
            const bool active = wuwa_shadow::state_swap_active() || target_active;
            if (active && wuwa_ui::Button("Stop now")) {
                wuwa_shadow::set_state_swap(0);
                wuwa_shadow::set_target_swap(0);
                wuwa_shadow::set_construct(0, 0);
                wuwa_shadow::set_eye_swap(0);
                wuwa_second_eye::set_window(0);
                wuwa_shadow::set_lod_sync(0);
                spdlog::info("[WuWaBench] stopped (menu)");
            }
            const auto mode = wuwa_shadow::construct_active() ? wuwa_shadow::construct_mode_names[static_cast<size_t>(wuwa_shadow::construct_active())] :
                wuwa_shadow::eye_swap_active() ? "eye_swap" :
                wuwa_shadow::target_swap_active() ? "target_swap" :
                wuwa_shadow::swap_mode_names[static_cast<size_t>(wuwa_shadow::swap_mode.load())];
            if (target_active) wuwa_ui::Text("Active: %s (targets swapped %llu, constructed %llu)", mode,
                static_cast<unsigned long long>(wuwa_shadow::target_swap_applied.load()),
                static_cast<unsigned long long>(wuwa_shadow::construct_applied.load()));
            else if (active) wuwa_ui::Text("Active: %s, %llu s left, applied %llu, restored %llu", mode,
                static_cast<unsigned long long>(wuwa_shadow::state_swap_remaining_ms() / 1000),
                static_cast<unsigned long long>(wuwa_shadow::swap_applied.load()),
                static_cast<unsigned long long>(wuwa_shadow::swap_restored.load()));
            else if (wuwa_shadow::faulted.load()) wuwa_ui::TextWrapped("Stopped: a write or restore failed. Restart the game before trying again.");
            else if (!wuwa_shadow::ready()) wuwa_ui::TextWrapped("Unavailable: the eye pair is not verified yet (or this game build is not supported).");
            else if (busy) wuwa_ui::TextWrapped("Unavailable while another graphics test runs.");
            else wuwa_ui::Text("Idle");
            static constexpr std::array<const char*, 4> verdicts{
                "Far tree: both eyes sway", "Far tree: left frozen", "Far tree: right frozen", "Visual problem (note it)"};
            for (size_t i = 0; i < verdicts.size(); ++i) {
                if (i) ImGui::SameLine();
                if (wuwa_ui::Button(verdicts[i])) {
                    spdlog::info("[WuWaBench] verdict=\"{}\" mode={} active={} remaining_ms={} applied={} restored={} skipped={} target_swaps={}",
                        verdicts[i], mode, active, wuwa_shadow::state_swap_remaining_ms(), wuwa_shadow::swap_applied.load(),
                        wuwa_shadow::swap_restored.load(), wuwa_shadow::swap_skipped.load(), wuwa_shadow::target_swap_applied.load());
                }
            }
            wuwa_ui::TextWrapped("Stand where the far tree freezes, start a window, close the menu and look, then press what you saw. Each start or stop may cause a one-frame blur.");
            ImGui::TreePop();
        }
    wuwa_ui::draw(*m_auto_mouse,"Automatically use mouse in game menus (legacy)");
    wuwa_ui::TextWrapped("Legacy automatic mouse can intercept game menu buttons. Manual L3 + LB adjustment remains the normal choice.");
}

void WuWaControlsComponent::on_draw_recording() {
    const auto profile=Framework::get_persistent_dir();
    refresh_recording_live();
    const auto state=m_video.state();
    if (!m_video.connected())
        wuwa_ui::TextWrapped("Keep WuWa VR Launcher running to record from here. Its browser tab can be closed.");
    else if (!m_video.available())
        wuwa_ui::TextWrapped("The recorder is missing from this launcher package.");
    else if (state=="starting") wuwa_ui::TextWrapped("Starting the recorder. Close the UEVR menu for a clear view.");
    else if (state=="recording") wuwa_ui::TextWrapped("Recording video. Close the UEVR menu for a clear view.");
    else if (state=="finishing") wuwa_ui::TextWrapped("Finishing the video. Please wait.");
    else if (state=="saved") wuwa_ui::TextWrapped("Recording saved. Use Open recordings in the launcher.");
    else if (state=="busy") wuwa_ui::TextWrapped("Wait for the launcher operation to finish.");
    else if (state=="error") wuwa_ui::TextWrapped("Recording failed. See the message below.");
    const bool busy=state=="starting" || state=="recording" || state=="finishing" || state=="busy";
    ImGui::BeginDisabled(busy || m_video.pending());
    wuwa_ui::draw(*m_video_fps,"Target recording rate");
    wuwa_ui::draw(*m_video_width,"Maximum pixels per eye");
    wuwa_ui::draw(*m_video_telemetry,"Include camera and controller data");
    ImGui::BeginDisabled(!m_video_telemetry->value());
    wuwa_ui::draw(*m_video_scene,"Include scene info (quest, dialogue, place)");
    ImGui::EndDisabled();
    wuwa_ui::draw(*m_video_sound,"Record sound (everything the PC plays)");
    {
        // 1.2.6: a microphone from the launcher's list, saved as its Windows ID; device names are shown as they are.
        std::vector<std::string> ids{"","default"}, names{wuwa_l10n::text("Off"),wuwa_l10n::text("Windows default microphone")};
        for (const auto& mic : m_video.microphones()) { ids.push_back(mic.id); names.push_back(wuwa_l10n::visual(mic.name)); }
        auto& chosen=m_video_microphone->value();
        auto current=static_cast<size_t>(std::find(ids.begin(),ids.end(),chosen)-ids.begin());
        if (current==ids.size()) { ids.push_back(chosen); names.push_back(wuwa_l10n::text("Chosen microphone (not connected)")); }
        const auto label=wuwa_l10n::label("Microphone (your voice in the video)");
        if (ImGui::BeginCombo(label.c_str(),names[current].c_str())) {
            for (size_t i=0;i<names.size();++i) {
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(names[i].c_str(),i==current)) chosen=ids[i];
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::BeginDisabled(chosen.empty());
        wuwa_ui::draw(*m_video_mic_volume,"Microphone volume (percent)");
        ImGui::EndDisabled();
        ImGui::BeginDisabled(chosen.empty() && !m_video_sound->value());
        wuwa_ui::draw(*m_video_sound_files,"Separate sound files (game.wav, microphone.wav)");
        ImGui::EndDisabled();
    }
    wuwa_ui::draw(*m_video_style,"Video style");
    wuwa_ui::draw(*m_showcase_pitch,"Showcase view height (degrees)");
    wuwa_ui::draw(*m_video_slow_stop,"Stop if the game slows down");
    ImGui::BeginDisabled(!m_video_slow_stop->value());
    wuwa_ui::draw(*m_video_slow_fps,"Slower than (fps)");
    wuwa_ui::draw(*m_video_slow_seconds,"For (seconds, on average)");
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!m_video.available() || busy || m_video.pending());
    if (wuwa_ui::Button("Start video recording")) {
        constexpr int rates[]{30,45,60},widths[]{720,1024,1280,1536,2048};
        if (m_video.submit(profile,true,rates[std::clamp(m_video_fps->value(),0,2)],
                      widths[std::clamp(m_video_width->value(),0,4)],m_video_telemetry->value(),
                      std::clamp(m_video_style->value(),0,3),static_cast<int>(std::lround(m_showcase_pitch->value())),m_video_sound->value(),
                      m_video_microphone->value(),static_cast<int>(std::lround(m_video_mic_volume->value())),m_video_sound_files->value(),
                      slow_rule().first,slow_rule().second)) {
            m_recording_live_seen.store(GetTickCount64(),std::memory_order_relaxed);
            m_recording_live.store(true,std::memory_order_relaxed);
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!m_video.available() || (state!="starting" && state!="recording") || m_video.pending());
    if (wuwa_ui::Button("Stop video recording")) m_video.submit(profile,false);
    ImGui::EndDisabled();
    if (m_video.pending()) wuwa_ui::TextWrapped("Waiting for the launcher...");
    const auto message=m_video.message();
    if (!message.empty()) wuwa_ui::TextWrapped("%s",message.c_str());
    wuwa_ui::TextWrapped("SteamVR and the updated OpenXR Simulator are supported. VDXR capture is not available yet. Video has no audio and stops after five minutes. Actual frame rate depends on the game.");
    wuwa_ui::TextWrapped("Simulator: keep its preview open, choose Both eyes / side-by-side, and turn Full render off. Recording uses the preview size.");
    ImGui::Separator();
    wuwa_ui::draw(*m_desktop_hud,"HUD in the desktop window");
    wuwa_ui::draw(*m_steady_desktop,"Steady desktop view (for OBS and streaming)");
    ImGui::BeginDisabled(!m_steady_desktop->value());
    wuwa_ui::draw(*m_steady_desktop_seconds,"Steadiness (seconds of smoothing)");
    ImGui::EndDisabled();
    wuwa_ui::TextWrapped("Smooths head shake out of the game window, so OBS records a calm, full-resolution view with game audio. The headset image is not changed. The window shows a slightly narrower view so the picture can move inside it.");
    ImGui::Separator();
    const bool run_active = wuwa_run::active();
    if (wuwa_ui::Button(run_active ? "End run" : "Start run")) {
        if (run_active) wuwa_run::end(profile, "manual");
        else wuwa_run::start(profile, "manual");
    }
    wuwa_ui::TextWrapped("%s", run_status().c_str());
    wuwa_ui::draw(*m_run_auto, "Start and end treadmill runs automatically");
    wuwa_ui::TextWrapped("With Reality Runner open, 10 seconds of walking starts a run and 5 minutes without walking ends it. The WuWa VR menu has the same switch on its Controls page.");
    wuwa_ui::TextWrapped("Your route in the game is saved once a second (UEVR profile > wuwa-runs), so no map screenshots are needed. Each start and end flashes a magenta square in the desktop view, so an OBS video lines up with the route.");
    ImGui::Separator();
    bool hide_ids=m_privacy->value()>0;
    if (ImGui::Checkbox(wuwa_l10n::label("Hide player IDs").c_str(),&hide_ids)) m_privacy->value()=hide_ids?1:0;
    if (hide_ids) wuwa_ui::draw(*m_privacy_profile,"Hide player IDs in menus too");
}

void WuWaControlsComponent::on_draw_ui() {
    wuwa_ui::draw(*m_camera,"Camera view");
    if (m_camera->value()==2 && wuwa_ui::Button("Leave freecam")) m_camera->value()=0;
    wuwa_ui::draw(*m_walk,"Walk by default; hold RB for normal speed");
    wuwa_ui::draw(*m_recenter_position,"L3 + A also resets headset position (seated)");
    if (wuwa_ui::Button("Reset headset position and direction now")) recenter(true);
    wuwa_ui::TextWrapped("Recenter keeps world scale and camera offsets. Simulator Home resets only the simulator, not the game's VR origin.");
    ImGui::BeginDisabled(!m_mouse->value());
    wuwa_ui::draw(m_adjust,"HUD / mouse adjustment ON (L3 + LB toggles)");
    ImGui::EndDisabled();
    if (wuwa_ui::TreeNode("HUD and focus comfort")) {
        wuwa_ui::draw(*m_keep_camera,"Keep camera and head hiding during Alt-Tab / UEVR settings");
        wuwa_ui::TextWrapped("Input still pauses when WuWa loses focus. Real game menus temporarily restore the game camera and character visibility.");
        wuwa_ui::draw(*m_keep_mouse,"Keep the mouse in the game window");
        wuwa_ui::TextWrapped("On: while the game is in front, the mouse stops at the window's edges, as in the flat game, so it cannot slip onto another monitor. Alt-Tab frees it. Off: the mouse moves freely between monitors.");
        wuwa_ui::draw(*m_warn_hidden_ui,"Warn when a menu opens with game UI hidden");
        wuwa_ui::TextWrapped("Hidden UI stays quiet during normal gameplay. A recovery notice appears only when the game cursor or a known menu-rendering path indicates a menu. L3 + B restores UI. An unknown menu may not be detected; UEVR settings always retain the Show game UI button.");
        wuwa_ui::TextWrapped("Close UEVR, press L3 + LB once, then release the controller. Left stick moves the cursor; A clicks, B goes back, X + stick scrolls. LT/RT moves the HUD nearer/farther; LB/RB lowers/raises it. L3 + LB again returns to normal controls. Adjustment pauses freecam flight and starts off each launch.");
        wuwa_ui::TextWrapped("Settings: D-pad selects, A activates, left stick scrolls the focused pane. Mouse wheel also scrolls. Release RT first: holding it adjusts the camera instead.");
        ImGui::TreePop();
    }
    if (wuwa_ui::TreeNode("Camera customization")) {
        wuwa_ui::draw(*m_fixed_distance,"Fixed camera distance (game units)");
        wuwa_ui::draw(*m_fixed_height,"Fixed camera height above pawn (game units)");
        wuwa_ui::draw(*m_free_style,"Freecam movement style");
        // Speed drives Polar fly and the hover drone; turn speed every style but acro, which has its own rates.
        if (m_free_style->value()<=1) wuwa_ui::draw(*m_free_speed,"Freecam movement speed");
        if (m_free_style->value()<=2) wuwa_ui::draw(*m_free_turn,"Freecam turning speed");
        if (m_free_style->value()==1) {
            wuwa_ui::draw(*m_drone_response,"Drone response (higher = less drift)");
            wuwa_ui::TextWrapped("Hover drone: left stick moves horizontally, right stick looks, LT rises, LB descends, RT boosts. Release the stick to settle into a hover.");
        } else if (m_free_style->value()==2) {
            wuwa_ui::draw(*m_plane_speed,"Plane cruise speed (game units / second)");
            wuwa_ui::TextWrapped("Plane: right stick pitches/banks, left stick X steers yaw. RT increases cruise speed, LT decreases it. Hold LB to brake, RB to boost. Double R3 exits. Cruise pauses when focus or controller samples are lost; release controls then move a stick to rearm after Alt-Tab.");
        } else if (m_free_style->value()==3) {
            wuwa_ui::TextWrapped("Acro: right stick controls roll/pitch rates; left stick X controls yaw. Stick forward pitches down. Centered sticks stop rotation without levelling. Gravity, thrust and momentum keep acting while armed. Full camera roll is part of this mode.");
            wuwa_ui::draw(*m_acro_throttle,"Acro throttle control");
            wuwa_ui::TextWrapped("Release RT (Xbox) or pull left stick fully down (Mode 2), then tap RB to arm. Tap RB again or hold LB to pause/disarm. LB + RB levels the drone and stops it. Double R3 exits. Focus loss, menus and shortcut chords pause/disarm it; arm again to resume.");
            if (m_acro_throttle->value()==1)
                wuwa_ui::TextWrapped("Mode 2: centered left stick means 50%% throttle. An Xbox stick springs back to center; hold it down for zero throttle.");
            wuwa_ui::draw(*m_acro_rate,"Pitch / roll rate (degrees / second)");
            wuwa_ui::draw(*m_acro_yaw_rate,"Yaw rate (degrees / second)");
            wuwa_ui::draw(*m_acro_expo,"Stick expo (softens center)");
            wuwa_ui::draw(*m_acro_thrust,"Maximum thrust / weight");
            wuwa_ui::draw(*m_acro_drag,"Air drag (per second)");
            wuwa_ui::draw(*m_acro_tilt,"FPV camera upward tilt (degrees)");
            wuwa_ui::draw(*m_acro_invert_pitch,"Invert acro pitch stick");
        } else wuwa_ui::TextWrapped("Polar fly: left stick moves along view, right stick looks. LT rises, LB descends; RT boosts, double RT gives turbo.");
        if (m_free_style->value()!=3) wuwa_ui::draw(*m_flight_roll,"Show hover-drone / plane camera roll");
        wuwa_ui::TextWrapped("These modes move the viewpoint; the character stays put. Acro is a camera flight model, without motor, propeller or battery simulation.");
        ImGui::TreePop();
    }
    if (wuwa_ui::TreeNode("Advanced rendering and script diagnostics")) {
        wuwa_ui::draw(*m_sync_eye_lod,"Keep matched far-object detail (recommended)");
        wuwa_ui::TextWrapped("Keeps distant trees and props on the same level of detail in both eyes. This is the normal foliage repair; legacy comparison tests are separate.");
        wuwa_ui::draw(*m_terrain_detail,"Full ground detail");
        wuwa_ui::TextWrapped("Keeps the ground near you as detailed as in the flat game, so stone steps and ledges are not covered by dirt and your feet do not sink in. Full VR only; the stereo and mono screens keep the game's setting. Recommended.");
        wuwa_ui::draw(*m_hide_cutscene_bars,"Hide cutscene bars in full VR");
        wuwa_ui::TextWrapped("With the game's Cutscene Mode on letterbox, black bars cover the world above and below story scenes. In full VR they are hidden; the stereo and mono screens keep them. Recommended.");
        wuwa_ui::draw(*m_refill_far_lighting,"Refresh far-lighting cache (limited workaround)");
        if (wuwa_ui::Button("Refill far lighting now")) wuwa_clv::request();
        wuwa_ui::draw(*m_ambient_occlusion,"Ambient occlusion (soft contact shadows)");
        wuwa_ui::TextWrapped("On by default: both eyes render with a symmetric view, so its shading matches on rocks, hills and roofs. Off is a little faster.");
        wuwa_ui::TextWrapped("Requests a bounded cascade-lighting-volume refresh after stereo starts or resumes, after detected teleports, or on request. It helped the tested ship/wheel lighting case; it is not a general fix for dark objects or character rims. Each refill can cause a short hitch.");
        wuwa_ui::draw(m_suppress_npc_rim,"Hide character rim lighting (optional workaround)");
        wuwa_ui::TextWrapped("Optional workaround, off by default. Removes toon-depth rim lighting from all characters using it, including nearby characters. This hides the observed extra eye contour; it does not repair the underlying stereo cause. Restores the prior value when disabled, in 2D screen mode, or when native VR is inactive.");
        const auto rim_status = wuwa_rim::status();
        wuwa_ui::TextWrapped("%s",wuwa_rim::message(rim_status.code));
        std::scoped_lock lock{m_bridge_mutex};
        wuwa_ui::TextWrapped("%s", m_script_status.c_str());
        ImGui::TreePop();
    }
}

void WuWaControlsComponent::on_draw_first_person() {
        if (wuwa_ui::Button(m_camera->value()==3 ? "Leave first person" : "Enter first person"))
            m_camera->value()=m_camera->value()==3 ? 0 : 3;
        wuwa_ui::TextWrapped("L3 + View toggles first person. These settings apply when first person is active.");
        wuwa_ui::draw(*m_fp_motion,"First person motion");
        wuwa_ui::draw(*m_mesh,"First person character visibility");
        if (wuwa_ui::TreeNode("First-person position")) {
            wuwa_ui::draw(*m_fp_forward,"First person forward offset");
            wuwa_ui::draw(*m_fp_right,"First person right offset");
            wuwa_ui::draw(*m_fp_up,"First person height offset");
            wuwa_ui::TextWrapped("While playing in first person, hold L3 + Y to raise eye level or L3 + X to lower it. This lets you see the result with this menu closed.");
            if (wuwa_ui::Button("Lower eye level by 5")) m_fp_up->value() = (std::max)(-100.0f, m_fp_up->value() - 5.0f);
            ImGui::SameLine();
            if (wuwa_ui::Button("Raise eye level by 5")) m_fp_up->value() = (std::min)(100.0f, m_fp_up->value() + 5.0f);
            ImGui::TreePop();
        }
        if (m_fp_motion->value()==3 && (VR::get()->get_aim_method()!=VR::AimMethod::GAME || VR::get()->is_decoupled_pitch_enabled())) {
            wuwa_ui::TextWrapped("Full animation is paused: headset/controller aim or Decoupled Pitch conflicts with animated head turning. Game-view rotation is being used; head position still follows the character.");
            if (wuwa_ui::Button("Use game aim for full animation")) {
                VR::get()->set_aim_method(VR::AimMethod::GAME);
                if (const auto value=VR::get()->get_value("VR_AimModifyPlayerControlRotation")) value->set("false");
                VR::get()->set_decoupled_pitch(false);
            }
        }
        if (m_fp_motion->value()==3)
            wuwa_ui::TextWrapped("Full animation follows character turns and can be intense. L3 + D-pad Down returns to your previous motion choice.");
        if (wuwa_ui::TreeNode("Animation comfort")) {
            wuwa_ui::TextWrapped("L3 + D-pad Down toggles full animation follow and your previous first-person motion. Custom keeps your saved settings. The other choices sample the head after animation. Animated position preserves normal stick aiming. Full animation follows character turns and bone rotation; it can be intense.");
            int stick_choice=m_fp_look->value()==2 ? 1 : 0;
            const char* choices[]{"Exact animation", "Use game view while either stick moves"};
            if (wuwa_ui::Combo("Full animation: stick override",&stick_choice,choices,2)) m_fp_look->value()=stick_choice==1 ? 2 : 0;
            if (m_fp_look->value()==1) wuwa_ui::TextWrapped("Legacy pitch-only override is active; choose either option above to replace it.");
            ImGui::BeginDisabled(m_fp_look->value()!=2);
            wuwa_ui::draw(*m_fp_smooth,"Smooth transition between animation and game view");
            if (m_fp_smooth->value()) wuwa_ui::draw(*m_fp_blend_time,"Transition duration (seconds)");
            ImGui::EndDisabled();
            wuwa_ui::TextWrapped("Smoothing blends stick handovers and reported movement-state changes, such as takeoff/landing. It starts enabled on the supplied profile. Head position stays current; ordinary aiming and animation are immediate after the handover. Off restores the instant switch.");
            wuwa_ui::TextWrapped("Game-view override shows the game's camera direction while either stick is used, then returns to animation 0.4 seconds after release. Full animation and headset view can still disagree with movement or target selection; aim alignment remains under investigation. These options never rotate or move the character for you.");
            if (wuwa_ui::TreeNode("Custom motion settings")) {
                ImGui::BeginDisabled(m_fp_motion->value()!=0);
                wuwa_ui::draw(*m_fp_animation,"Follow animated head / neck position (Custom)");
                wuwa_ui::draw(*m_fp_horizon,"Keep first person horizon level (Custom)");
                wuwa_ui::draw(*m_fp_late,"Refresh position before drawing (Custom)");
                ImGui::EndDisabled();
                wuwa_ui::TextWrapped("Horizon level removes the game's camera pitch from the VR view. Turn it off for right-stick up/down look, and switch off Decouple game camera pitch below. Head aiming is an alternative; grapple selection still needs game testing.");
                ImGui::TreePop();
            }
            ImGui::TreePop();
        }
        if (wuwa_ui::TreeNode("Aiming and right-stick pitch")) {
            wuwa_ui::draw(*m_fp_look,"All stick overrides (includes legacy pitch-only)");
            wuwa_ui::TextWrapped("These are UEVR's existing global aim settings, shared with VR > Input. They are not limited to first person.");
            for (const auto& [key,label] : {std::pair{"VR_AimMethod","Aim direction"},
                    std::pair{"VR_AimModifyPlayerControlRotation","Send aim to player control rotation"},
                    std::pair{"VR_DecoupledPitch","Decouple game camera pitch"}}) {
                if (const auto value=VR::get()->get_value(key)) wuwa_ui::draw(*value,label);
            }
            if (wuwa_ui::Button("Try headset aim")) {
                VR::get()->set_aim_method(VR::AimMethod::HEAD);
                if (const auto value=VR::get()->get_value("VR_AimModifyPlayerControlRotation")) value->set("true");
            }
            ImGui::SameLine();
            if (wuwa_ui::Button("Use right-stick pitch")) {
                VR::get()->set_aim_method(VR::AimMethod::GAME);
                if (const auto value=VR::get()->get_value("VR_AimModifyPlayerControlRotation")) value->set("false");
                VR::get()->set_decoupled_pitch(false);
                m_fp_horizon->value()=false;
                m_fp_motion->value()=2;
            }
            wuwa_ui::TextWrapped("Headset aim selects Head and sends that direction to the game; the stick still turns. Right-stick pitch selects Game, disables control-rotation override and both pitch locks. Neither changes LB + Y or the selected utility.");
            ImGui::TreePop();
        }
        if (wuwa_ui::TreeNode("Character visibility details")) {
            if (m_mesh->value()==4) wuwa_ui::TextWrapped("Default: keeps the body visible and head bones hidden, with a full shadow copy. Original non-casting/hidden equipment stays excluded. Copies are removed on exit, menus, rig changes or script reset. Unsupported rigs report a fallback below.");
            wuwa_ui::TextWrapped("Animation off: stable height relative to the character root. On: follow the head, or reconstruct it from a visible parent bone when the head is hidden. This follows leaning and sprinting but can add bobbing. Missing rig support falls back to the stable anchor; see the status below.");
            wuwa_ui::TextWrapped("Hide head bones keeps the visible body, but also removes the head from its shadow. Hide body; keep original shadows requests hidden shadows only from the game's original visible shadow casters; it does not enable unused wings or effect rigs. Shadow support depends on the character/material.");
            wuwa_ui::TextWrapped("A hidden head bone has no usable animated pose: the neck supplies an approximation. For actual head-bone tracking choose Keep entire character visible or Hide body; keep original shadows. Separate accessories without a head bone may remain visible in head-only mode. Exit and re-enter first person in a neutral pose to recalibrate. Offsets use game units. L3 + A recenters headset/simulator displacement.");
            ImGui::TreePop();
        }
    if (wuwa_ui::TreeNode("First-person script status")) {
        std::scoped_lock lock{m_bridge_mutex};
        wuwa_ui::TextWrapped("%s", m_script_status.c_str());
        ImGui::TreePop();
    }

}

nlohmann::json WuWaControlsComponent::diagnostic_status() {
    // Copy the script's report under the bridge lock; never inspect UObject
    // pointers, change camera state or generate input from this heartbeat.
    nlohmann::json result;
    {
        std::scoped_lock lock{m_bridge_mutex};
        const auto age = m_received == std::chrono::steady_clock::time_point{} ? int64_t{-1}
            : std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - m_received).count();
        result = {{"script_status", m_script_status}, {"script_age_ms", age},
            {"script_fresh", age >= 0 && age <= 1000}, {"game_menu", m_game_menu},
            {"hud_mouse",m_adjust.value() || m_mouse_state.active}};
    }
    // Developer input leases consume only this bounded native/script status;
    // the XInput callback never locks this component or follows camera objects.
    const auto game_window=g_framework->get_window();
    result["strict_game_foreground"]=game_window && GetForegroundWindow()==game_window;
    result["native_menu"]=wuwa_menu::detected(GetTickCount64(),false);
    result["uevr_menu"]=g_framework->is_drawing_ui();
    result["motion_active"]=VR::get()->is_using_controllers();
    result["passthrough"]=VR::get()->physical_gamepad_passthrough();
    result["slot_filter"]=VR::get()->gamepad_slot_filter();
    result["playstation_shortcuts"]=m_playstation_status.get();
    // "Eligible" is deliberately not a claim that the user can see/read it.
    result["sheet_state"] = !m_cards->value() ? "off"
        : g_framework->is_drawing_ui() ? "hidden_by_uevr_menu"
        : !VR::get()->is_hmd_active() ? "headset_inactive" : card_visible() ? "shown" : "eligible";
    result["hidden_ui_warning"] = menu_warning_active();
    result["mouse_mode_warning"] = mode_warning_active();
    result["profile_defaults_available"] = !m_recovery.supplied().empty();
    result["streamer_privacy"] = m_privacy->value();
    return result;
}

bool WuWaControlsComponent::menu_warning_active() const {
    if (!wuwa_test::is_wuwa() || !m_warn_hidden_ui->value() || VR::get()->is_gui_enabled()) return false;
    return wuwa_menu::detected(GetTickCount64(),fresh_menu_cursor());
}

bool WuWaControlsComponent::fresh_menu_cursor() const {
    std::scoped_lock lock{m_bridge_mutex};
    return m_game_menu && m_received!=std::chrono::steady_clock::time_point{} &&
        std::chrono::steady_clock::now()-m_received<=std::chrono::milliseconds(1000);
}

bool WuWaControlsComponent::menu_warning_visible() const {
    return !g_framework->is_drawing_ui() && VR::get()->is_hmd_active() && menu_warning_active();
}

bool WuWaControlsComponent::mode_warning_active() const {
    if (!wuwa_test::is_wuwa() || !m_enabled->value() || !m_mouse->value() || VR::get()->physical_gamepad_passthrough()) return false;
    if (m_adjust.get()=="true") return true;
    std::scoped_lock lock{m_bridge_mutex};
    return m_auto_mouse->value() && m_mouse_state.active && !m_mouse_state.utility &&
        m_received!=std::chrono::steady_clock::time_point{} &&
        std::chrono::steady_clock::now()-m_received<=std::chrono::milliseconds(1000);
}

bool WuWaControlsComponent::status_warning_visible() const {
    // A visible card shows both recovery states itself. The VR menu's cinematic
    // note, the first-launch tip and the view chip show for a few seconds, but
    // a card you are holding up comes first.
    if (g_framework->is_drawing_ui() || !VR::get()->is_hmd_active()) return false;
    wuwa_sheet::CardState held;
    if (m_cards->value() && held_card(held)) return false;
    return wuwa_menu_host::hint_active() || tip_kind() != 0 || slow_notice_active() ||
        (!floor_visible() && (menu_warning_active() || mode_warning_active()));
}

bool WuWaControlsComponent::slow_notice_active() const {
    return GetTickCount64() < m_slow_notice_until.load(std::memory_order_relaxed);
}

namespace {
// The system cursor over the game window, in client pixels (ImGui's DisplaySize); false outside it.
bool vr_cursor_position(ImVec2& out) {
    const auto window = g_framework->get_window();
    POINT point{};
    RECT client{};
    if (window == nullptr || !GetCursorPos(&point) || !ScreenToClient(window, &point) || !GetClientRect(window, &client)) return false;
    if (point.x < 0 || point.y < 0 || point.x >= client.right || point.y >= client.bottom) return false;
    out = {(float)point.x, (float)point.y};
    return true;
}

// The cursor shows for a while after the mouse last moved, so a controller player's menus stay clean,
// and hides at once on controller input until the mouse moves again (the game shows its own ring).
bool vr_cursor_moved_recently() {
    static std::atomic<uint64_t> last_position{UINT64_MAX}, moved_at{};
    POINT point{};
    if (!GetCursorPos(&point)) return false;
    const auto packed = (uint64_t)(uint32_t)point.x << 32 | (uint32_t)point.y;
    const auto now = GetTickCount64();
    if (last_position.exchange(packed, std::memory_order_relaxed) != packed) moved_at.store(now, std::memory_order_relaxed);
    const auto moved = moved_at.load(std::memory_order_relaxed);
    return moved != 0 && now - moved <= 10000 && moved > wuwa_input_activity::last_gamepad();
}

// A classic arrow, tip at the hot spot, outlined so it reads on light and dark UI.
void draw_vr_cursor(ImDrawList* list, ImVec2 tip, float scale) {
    const auto at = [&](float x, float y) { return ImVec2{tip.x + x * scale, tip.y + y * scale}; };
    const ImVec2 outline[]{at(0, 0), at(0, 17), at(4, 13), at(7, 19.5f), at(9.5f, 18.5f), at(6.5f, 12), at(12, 12)};
    const ImVec2 head[]{at(0, 0), at(0, 17), at(4, 13), at(6.5f, 12), at(12, 12)};
    const ImVec2 tail[]{at(4, 13), at(7, 19.5f), at(9.5f, 18.5f), at(6.5f, 12)};
    const auto white = IM_COL32(255, 255, 255, 255), black = IM_COL32(0, 0, 0, 255);
    list->AddConvexPolyFilled(head, IM_ARRAYSIZE(head), white);
    list->AddConvexPolyFilled(tail, IM_ARRAYSIZE(tail), white);
    list->AddPolyline(outline, IM_ARRAYSIZE(outline), black, ImDrawFlags_Closed, std::max(1.5f, scale * 0.9f));
}
}

bool WuWaControlsComponent::mouse_in_use() const {
    // The game itself shows its cursor (menus, Alt) and the mouse moved lately.
    if (!wuwa_test::is_wuwa() || g_framework->get_window() == nullptr) return false;
    if (!fresh_menu_cursor() || !vr_cursor_moved_recently()) return false;
    DWORD process{};
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    ImVec2 position{};
    return process == GetCurrentProcessId() && vr_cursor_position(position);
}

bool WuWaControlsComponent::cursor_visible() const {
    // Only over the game UI panel: never with a menu, warning or held card using the overlay.
    if (!wuwa_test::is_wuwa() || g_framework->get_window() == nullptr || g_framework->is_drawing_ui()) return false;
    auto& vr = VR::get();
    if (!vr->is_hmd_active() || !vr->is_gui_enabled() || status_warning_visible() || floor_visible()) return false;
    return mouse_in_use();
}

bool WuWaControlsComponent::floor_visible() const {
    // A guided test plan uses the card's place for its current step. The overlay is one panel, so
    // the step card, like the pinned card, steps aside while the mouse is in use (test 16: with
    // either one up the VR cursor never showed).
    return wuwa_test::is_wuwa() && !g_framework->is_drawing_ui() && VR::get()->is_hmd_active() &&
        (card_visible() || (wuwa_menu_host::overlay_wanted() && !mouse_in_use()));
}

namespace {
// The card rises into place, and sinks away when let go.
constexpr uint64_t card_rise_ms = 180, card_sink_ms = 160;
}

float WuWaControlsComponent::floor_width() const { return card_visible() ? m_card_width->value() : 1.5f; }

bool WuWaControlsComponent::held_card(wuwa_sheet::CardState& state) const {
    {
        // The VR key held for half a second: the keyboard card (the chord keys light up on it).
        std::scoped_lock lock{m_kb_mutex};
        if (m_kb.vr_held() && GetTickCount64() - m_kb_vr_since >= 500) {
            state.card = wuwa_sheet::Card::keyboard;
            state.keys = m_kb.chords();
            return true;
        }
    }
    const auto text = m_card.get();
    char kind[8]{};
    unsigned buttons{};
    int lt{}, rt{};
    if (text.empty() || std::sscanf(text.c_str(), "%7[a-z0-9]:%u:%d:%d", kind, &buttons, &lt, &rt) != 4) return false;
    state.card = std::string_view{kind} == "views" ? wuwa_sheet::Card::views : wuwa_sheet::Card::l3;
    state.buttons = buttons;
    state.lt = lt != 0;
    state.rt = rt != 0;
    return true;
}

namespace {
// How many view switches show the hint before it switches itself off.
constexpr int view_hint_count = 5;
}

bool WuWaControlsComponent::card_visible() const {
    const bool eligible = wuwa_test::is_wuwa() && m_cards->value() && !g_framework->is_drawing_ui() && VR::get()->is_hmd_active();
    wuwa_sheet::CardState state;
    // A loaded test plan's step keeps the card's place unless you hold a card up. A pinned
    // card sinks while the mouse is in use, so the VR cursor can use the overlay, and rises
    // again 10 s after the mouse stops.
    const bool holding = eligible && held_card(state);
    const bool wanted = eligible && (holding || (m_pin_card->value() && !wuwa_menu_host::overlay_wanted() && !mouse_in_use()));
    const auto now = GetTickCount64();
    std::scoped_lock lock{m_card_mutex};
    if (!eligible) {
        m_card_up = false;
        m_card_released = 0;
        return false;
    }
    if (wanted) {
        // A pinned card follows when you turn well away from it: it rises again
        // in front of you.
        bool follow = false;
        if (m_card_up && !holding) {
            glm::vec3 back{};
            card_anchor(back);
            follow = glm::dot(back, m_card_back) < 0.5f;
        }
        if (!m_card_up || follow) {
            m_card_up = true;
            m_card_since = now;
            m_card_anchor = card_anchor(m_card_back);
        }
        m_card_released = 0;
        return true;
    }
    if (m_card_up) {
        m_card_up = false;
        m_card_released = now;
    }
    return m_card_released != 0 && now - m_card_released < card_sink_ms;
}

Matrix4x4f WuWaControlsComponent::card_anchor(glm::vec3& out_back) const {
    // Where the head faces when the card is called up, level, below the line of
    // sight (Card height; above it with Card place) and tilted to face the eyes. It
    // then stays put, so a glance down (or up) reads it and looking around leaves it behind.
    auto& vr = VR::get();
    const auto head = vr->get_transform(vr->get_hmd_index());
    glm::vec3 back{head[2].x, 0.0f, head[2].z};
    // Looking straight down: the top of the head points forward.
    if (glm::length(back) < 0.2f) back = glm::vec3{-head[1].x, 0.0f, -head[1].z};
    if (glm::length(back) < 0.01f) back = glm::vec3{0.0f, 0.0f, 1.0f};
    back = glm::normalize(back);
    out_back = back;
    const glm::vec3 up{0.0f, 1.0f, 0.0f}, right = glm::cross(up, back);
    Matrix4x4f basis{1.0f};
    basis[0] = glm::vec4{right, 0.0f};
    basis[1] = glm::vec4{up, 0.0f};
    basis[2] = glm::vec4{back, 0.0f};
    const float above = m_card_place->value() == 1 ? -1.0f : 1.0f;
    const float distance = m_card_distance->value(), below = above * glm::radians(m_card_below->value());
    auto transform = basis * glm::rotate(-below, glm::vec3{1.0f, 0.0f, 0.0f});
    const glm::vec3 eye{head[3]};
    transform[3] = glm::vec4{eye - back * (distance * std::cos(below)) - up * (distance * std::sin(below)), 1.0f};
    return transform;
}

int WuWaControlsComponent::tip_kind() const {
    if (!wuwa_test::is_wuwa() || !m_cards->value()) return 0;
    const auto now = GetTickCount64();
    auto& vr = VR::get();
    const int view = vr->is_using_mono_theatre() ? 2 : vr->is_using_2d_screen() ? 1 : 0;
    {
        // After a view switch: what you are in and how to get back, for 3 seconds,
        // for the first five switches. The fifth turns View hints off.
        std::scoped_lock lock{m_card_mutex};
        if (m_view_seen >= 0 && view != m_view_seen && m_view_hints->value()) {
            m_view_chip_until = now + 3000;
            m_view_hint = (std::max)(m_view_hints_shown->value(), 0) + 1;
            if (m_view_hint >= view_hint_count) {
                m_view_hints->value() = false;
                m_view_hints_shown->value() = 0;
            } else {
                m_view_hints_shown->value() = m_view_hint;
            }
            g_framework->deferred_save_config();
        }
        m_view_seen = view;
        if (now < m_view_chip_until) return 2;
    }
    return now < m_tip_until.load() ? 1 : 0;
}

bool WuWaControlsComponent::playing_in_headset() const {
    if (!game_focused() || !VR::get()->is_hmd_active() || menu_warning_active()) return false;
    std::scoped_lock lock{m_bridge_mutex};
    return !m_game_menu && m_received != std::chrono::steady_clock::time_point{} &&
        std::chrono::steady_clock::now() - m_received <= std::chrono::milliseconds(1000);
}

void WuWaControlsComponent::update_setup() {
    // 1.2.7 (owner, 5 Nov 2026): the VR setup opens by itself once, after 4 s of play in the headset, until
    // it is answered or skipped. Closing it half way brings it back next launch, not this one.
    if (m_setup_tried || !wuwa_test::is_wuwa()) return;
    if (!wuwa_menu_host::setup_pending()) {
        m_setup_tried = true;
        return;
    }
    const auto now = GetTickCount64();
    if (g_framework->is_drawing_ui() || !playing_in_headset()) {
        m_setup_eligible_since = 0;
        return;
    }
    if (m_setup_eligible_since == 0) m_setup_eligible_since = now;
    if (now - m_setup_eligible_since < 4000) return;
    m_setup_tried = true;
    spdlog::info("[WuWa] VR setup: opening (first launch)");
    wuwa_menu_host::start_setup();
    g_framework->set_draw_ui(true);
}

void WuWaControlsComponent::update_tip() {
    // On the first three launches, one line under your view once play has
    // started (script reporting, headset on, no menus), for 12 seconds.
    if (m_tip_done || !wuwa_test::is_wuwa()) return;
    // Keyboard players get their own three tips (1.2.7), whatever the controller tips already shown.
    auto& shown = keyboard_in_use() ? m_kb_tips_shown->value() : m_tips_shown->value();
    if (!m_cards->value() || shown >= 3) {
        m_tip_done = true;
        return;
    }
    // Not under the menu (1.2.7: the VR setup opens at the same moment and would use up the tip).
    const bool playing = !g_framework->is_drawing_ui() && playing_in_headset();
    const auto now = GetTickCount64();
    if (!playing) {
        m_tip_eligible_since = 0;
        return;
    }
    if (m_tip_eligible_since == 0) m_tip_eligible_since = now;
    if (now - m_tip_eligible_since < 4000) return;
    m_tip_until.store(now + 12000);
    m_tip_done = true;
    shown = shown + 1;
    g_framework->deferred_save_config();
}

void WuWaControlsComponent::refresh_recording_live() {
    m_video.poll(Framework::get_persistent_dir());
    const auto now=GetTickCount64();
    const bool was_live=m_recording_live.load(std::memory_order_relaxed);
    // No readable, fresh status is not "stopped": the launcher writes it every half second, and in a lag spiral
    // it falls more than 5 s behind while the recorder keeps capturing. So a recording counts as running for up to
    // two minutes after the last word of it.
    if (!m_video.connected()) {
        if (was_live && now-m_recording_live_seen.load(std::memory_order_relaxed)<120000) return;
        m_recording_live.store(m_video.pending() && was_live,std::memory_order_relaxed);
        return;
    }
    const auto state=m_video.state();
    // Starting and finishing count too: frames are captured around both.
    const bool live=state=="starting" || state=="recording" || state=="finishing";
    if (live) m_recording_live_seen.store(now,std::memory_order_relaxed);
    m_recording_live.store(live || (m_video.pending() && was_live),std::memory_order_relaxed);
}

std::string WuWaControlsComponent::menu_recording_state() {
    refresh_recording_live();
    if (!m_video.connected()) return "offline";
    if (!m_video.available()) return "unavailable";
    return m_video.pending() ? "waiting" : m_video.state();
}

void WuWaControlsComponent::menu_recording_toggle() {
    const auto profile=Framework::get_persistent_dir();
    m_video.poll(profile,true);
    const auto state=m_video.state();
    if (state=="starting" || state=="recording") {
        m_recording_stop_asked.store(GetTickCount64(),std::memory_order_relaxed);
        m_video.submit(profile,false); return;
    }
    constexpr int rates[]{30,45,60},widths[]{720,1024,1280,1536,2048};
    // A recording counts from the request on, before the launcher reports "starting".
    if (m_video.submit(profile,true,rates[std::clamp(m_video_fps->value(),0,2)],
                  widths[std::clamp(m_video_width->value(),0,4)],m_video_telemetry->value(),
                  std::clamp(m_video_style->value(),0,3),static_cast<int>(std::lround(m_showcase_pitch->value())),m_video_sound->value(),
                  m_video_microphone->value(),static_cast<int>(std::lround(m_video_mic_volume->value())),m_video_sound_files->value(),
                  slow_rule().first,slow_rule().second)) {
        m_recording_live_seen.store(GetTickCount64(),std::memory_order_relaxed);
        m_recording_live.store(true,std::memory_order_relaxed);
    }
}

std::pair<int,int> WuWaControlsComponent::slow_rule() const {
    if (!m_video_slow_stop->value()) return {0,20};
    return {std::clamp(static_cast<int>(std::lround(m_video_slow_fps->value())),1,20),
            std::clamp(static_cast<int>(std::lround(m_video_slow_seconds->value())),5,60)};
}

void WuWaControlsComponent::draw_slow_recording_notice(ImDrawList* list, ImVec2 size) {
    // The launcher's status carries the last stop for the slow-game rule; each one is shown once, for 20 s, and only
    // when it is fresh (an older one is from before this game started, or already shown).
    if (const auto stop=m_video.slow_stop(); stop.ms>0 && stop.ms!=m_slow_notice_ms) {
        m_slow_notice_ms=stop.ms;
        if (wuwa_video::unix_ms()-stop.ms<60000) {
            m_slow_notice=stop; m_slow_notice_until.store(GetTickCount64()+20000,std::memory_order_relaxed);
            spdlog::warn("[WuWaRecording] The launcher stopped the recording: the game averaged {:.1f} fps, under {} fps for {} s",
                         stop.fps,stop.min_fps,stop.seconds);
        }
    }
    if (slow_notice_active())
        wuwa_sheet::draw_recording_stopped_warning(list,size,ImGui::GetFont(),m_slow_notice.min_fps,m_slow_notice.seconds);
}

Matrix4x4f WuWaControlsComponent::floor_transform() const {
    if (card_visible()) {
        Matrix4x4f anchor;
        uint64_t since{}, released{};
        {
            std::scoped_lock lock{m_card_mutex};
            anchor = m_card_anchor;
            since = m_card_since;
            released = m_card_released;
        }
        const auto now = GetTickCount64();
        float lower = released != 0 ? std::clamp((now - released) / float(card_sink_ms), 0.0f, 1.0f)
            : 1.0f - std::clamp((now - since) / float(card_rise_ms), 0.0f, 1.0f);
        lower = lower * lower * (3.0f - 2.0f * lower);
        // Below the view it rises into place; above, it comes down into place.
        anchor[3] -= glm::vec4{0.0f, (m_card_place->value() == 1 ? -0.12f : 0.12f) * lower, 0.0f, 0.0f};
        return anchor;
    }
    // A test plan's step card: below the recentered headset origin, tilted up.
    const auto basis = Matrix4x4f{glm::inverse(VR::get()->get_rotation_offset())};
    const auto center = Vector3f{VR::get()->get_standing_origin()} - Vector3f{basis[2]} * 0.65f - Vector3f{0.0f, 1.2f, 0.0f};
    auto transform = basis * glm::rotate(glm::radians(-60.0f), Vector3f{1.0f, 0.0f, 0.0f});
    transform[3] = glm::vec4{center, 1.0f};
    return transform;
}

namespace {
// Settings that belong to other mods (the portal), by config key.
bool setting_on(std::string_view key) {
    for (auto& mod : g_framework->get_mods()->get_mods()) {
        if (auto* value = mod->get_value(key)) {
            const auto text = value->get();
            return text == "true" || text == "1";
        }
    }
    return false;
}
}

void WuWaControlsComponent::draw_passive_overlay() {
    // Recordings started from the launcher window are seen here (twice a second).
    if (wuwa_test::is_wuwa()) refresh_recording_live();
    update_setup(); // first: it opens the menu, and the tip then waits for it to close
    update_tip();
    auto* list=ImGui::GetBackgroundDrawList();
    const auto size=ImGui::GetIO().DisplaySize;
    auto& vr=VR::get();
    const bool vr_controllers=vr->is_using_controllers();
    const int view=vr->is_using_mono_theatre() ? 2 : vr->is_using_2d_screen() ? 1 : 0;
    // Keyboard and mouse used last: cards, tips and notices name keys (the VR key as this layout prints it).
    const bool keyboard=keyboard_in_use() && !vr_controllers;
    // A PlayStation pad used last: cards and tips name its buttons (L1, R2, the face shapes) (1.2.7).
    const bool playstation=!keyboard && !vr_controllers && wuwa_input_activity::last_device()==1;
    if (keyboard) update_key_names();
    // Drawn last, over the card and the other notices, whichever way this function returns.
    const struct Last {
        WuWaControlsComponent* self; ImDrawList* list; ImVec2 size;
        ~Last() { if (wuwa_test::is_wuwa()) self->draw_slow_recording_notice(list,size); }
    } last{this,list,size};
    if (status_warning_visible()) {
        if (!floor_visible() && (menu_warning_active() || mode_warning_active())) {
            const bool hidden=menu_warning_active();
            const bool shortcut=m_enabled->value() && (keyboard || !vr->physical_gamepad_passthrough());
            if (hidden) wuwa_sheet::draw_hidden_ui_warning(list,size,ImGui::GetFont(),shortcut,true,keyboard);
            if (mode_warning_active()) wuwa_sheet::draw_mouse_mode_warning(list,size,ImGui::GetFont(),m_adjust.value(),hidden,keyboard);
        } else if (wuwa_menu_host::hint_active()) {
            wuwa_menu_host::draw_hint(list,size);
        } else if (tip_kind()==2) {
            static constexpr const char* names[]{N_("Full VR"),N_("Stereo screen"),N_("Mono theatre")};
            char note[512]{};
            std::snprintf(note,sizeof(note),wuwa_l10n::translate(
                "Hint %d of %d. It then switches off; View hints on the WuWa VR menu's HUD page turns it back on.").c_str(),
                m_view_hint,view_hint_count);
            if (keyboard) {
                wuwa_sheet::draw_tip(list,size,ImGui::GetFont(),names[view],
                    view==0 ? "{VR}+{1} for the stereo screen" : view==1 ? "{VR}+{1} for full VR" : "{VR}+{2} to leave mono",
                    false,wuwa_l10n::visual(note),true);
            } else {
                wuwa_sheet::draw_tip(list,size,ImGui::GetFont(),names[view],
                    view==0 ? "{LT}+{RT}, click {R3} for the stereo screen" : view==1 ? "{LT}+{RT}, click {R3} for full VR" :
                    "{LT}+{RT}, hold {R3} to leave mono",vr_controllers,
                    wuwa_l10n::visual(note),false,playstation);
            }
        } else if (tip_kind()!=0 && keyboard) {
            wuwa_sheet::draw_tip(list,size,ImGui::GetFont(),"New:",
                "hold {VR} to see the keyboard shortcuts \xC2\xB7 {Insert} opens the WuWa VR menu",false,{},true);
        } else if (tip_kind()!=0) {
            wuwa_sheet::draw_tip(list,size,ImGui::GetFont(),"New:",
                "hold {L3} or {LT}+{RT} to see what each button does \xC2\xB7 {L3}+{R3} opens the WuWa VR menu",vr_controllers,
                {},false,playstation);
        }
        return;
    }
    wuwa_menu_host::tick();
    if (!floor_visible()) {
        ImVec2 position{};
        // About the flat game's cursor size at 1440 lines; DisplaySize is the window's client area.
        if (cursor_visible() && vr_cursor_position(position)) draw_vr_cursor(list, position, std::max(1.0f, size.y / 1440.0f * 2.2f));
        return;
    }
    wuwa_sheet::CardState state;
    const bool held=m_cards->value() && held_card(state);
    if (held) {
        m_card_last=state;
        m_tip_until.store(0);
    }
    if (!card_visible()) {
        wuwa_menu_host::draw_step_overlay(list,size);
        return;
    }
    if (!held) state=m_pin_card->value() ? wuwa_sheet::CardState{} : m_card_last;
    // The pinned card is the keyboard one while the keyboard and mouse are in use; its keys light as pressed.
    if (!held && m_pin_card->value() && keyboard) state.card=wuwa_sheet::Card::keyboard;
    if (state.card==wuwa_sheet::Card::keyboard) {
        update_key_names();
        std::scoped_lock lock{m_kb_mutex};
        state.keys=m_kb.vr_held() ? m_kb.chords() : 0u;
    }
    state.freecam=m_camera->value()==2;
    state.wheel_lit=GetTickCount64()-m_kb_wheel_lit.load()<300;
    state.vr_controllers=vr_controllers;
    state.playstation=playstation;
    state.view=view;
    state.blur=m_stereo_dof->value();
    state.hide_near=m_hide_near->value();
    state.portal=setting_on("WindowMode_Enabled");
    state.diorama=vr->is_diorama_enabled();
    state.mouse_mode=m_adjust.value() || mode_warning_active();
    state.first_person=m_camera->value()==3;
    state.fixed_camera=m_camera->value()==1;
    // The camera script reports a nudge value only during story shots it can nudge.
    const auto nudge_now=story_nudge_now();
    state.story_nudge=m_story_nudge->value() && !nudge_now.empty();
    state.story_nudge_cm=state.story_nudge ? static_cast<float>(std::atof(nudge_now.c_str())) : 0.0f;
    state.ui_hidden=!vr->is_gui_enabled();
    state.pinned=m_pin_card->value();
    wuwa_sheet::draw_card(list,size,ImGui::GetFont(),state);
}

std::string WuWaControlsComponent::run_status() const {
    const auto totals = wuwa_run::totals();
    const auto clock = wuwa_run::clock_text(totals.duration_ms), walking = wuwa_run::clock_text(totals.walking_ms);
    const double km = totals.distance_cm / 100000.0;
    if (wuwa_run::active())
        return wuwa_ui::format("Run on: %s, walking %s, %.2f km in the game.", clock.c_str(), walking.c_str(), km);
    if (wuwa_run::has_finished_run())
        return wuwa_ui::format("Last run: %s, walking %s, %.2f km in the game.", clock.c_str(), walking.c_str(), km);
    if (m_run_auto->value() && wuwa_run::treadmill_app.load())
        return wuwa_l10n::translate(N_("Reality Runner is open: 10 seconds of walking starts a run."));
    return wuwa_l10n::translate(N_("No run yet. Start one here, or open Reality Runner and walk."));
}

namespace {
// Reads the game's LGUI texts for wuwa_privacy::Finder: offsets from the game's own reflection, every read guarded.
class LguiTexts {
public:
    struct Chars {
        std::array<wchar_t, 512> data;
        size_t size{};
        operator std::wstring_view() const { return {data.data(), size}; }
    };
    // text_class: LGUI.UIText, found by the camera script.
    bool resolve(uintptr_t text_class) {
        auto* found = reinterpret_cast<sdk::UClass*>(text_class);
        if (!found || !UObjectHook::get()->exists(found)) return false;
        const auto offset = [&](const wchar_t* name, const wchar_t* type) {
            auto* p = found->find_property(name);
            return p && p->get_class() && p->get_class()->get_name().to_string() == type ? p->get_offset() : -1;
        };
        m_name = offset(L"displayName", L"StrProperty");
        m_text = offset(L"text", L"StrProperty");
        m_parent = offset(L"AttachParent", L"ObjectProperty");
        m_class = m_name > 0 && m_text > 0 && m_parent > 0 ? found : nullptr;
        return m_class != nullptr;
    }
    bool ready() const { return m_class != nullptr; }
    bool exists(void* object) const { return UObjectHook::get()->exists(static_cast<sdk::UObjectBase*>(object)); }
    Chars name(void* object) const { return read(object, m_name); }
    Chars text(void* object) const { return read(object, m_text); }
    bool in_hud_view(void* object) const {
        for (int depth = 0; depth < 4; ++depth) {
            void* parent{};
            if (!wuwa_lgui_probe::detail::guarded_copy(&parent, static_cast<uint8_t*>(object) + m_parent, sizeof(parent)) || !parent || !exists(parent)) return false;
            // A parent can be a plain scene component without a name there; then this reads as empty or as something else.
            if (const auto name = read(parent, m_name); std::wstring_view{name} == L"UiView_UID_Prefab") return true;
            object = parent;
        }
        return false;
    }
    std::vector<void*> all() const {
        const auto set = UObjectHook::get()->get_objects_by_class(m_class);
        return {set.begin(), set.end()};
    }

private:
    static Chars read(void* object, int32_t offset) {
        struct { const wchar_t* data; int32_t count, room; } string{};
        Chars chars;
        if (!wuwa_lgui_probe::detail::guarded_copy(&string, static_cast<uint8_t*>(object) + offset, sizeof(string)) ||
            !string.data || string.count < 2 || string.count > string.room || string.room > 1 << 20) return chars;
        const auto size = (std::min)(static_cast<size_t>(string.count - 1), chars.data.size());
        if (wuwa_lgui_probe::detail::guarded_copy(chars.data.data(), string.data, size * sizeof(wchar_t))) chars.size = size;
        return chars;
    }
    sdk::UClass* m_class{};
    int32_t m_name{-1}, m_text{-1}, m_parent{-1};
};
LguiTexts id_texts;
wuwa_privacy::Finder<LguiTexts> id_finder;
}

void WuWaControlsComponent::IdTextClass::set(const std::string& address) {
    if (!wuwa_test::is_wuwa() || id_texts.ready()) return;
    const auto text_class = static_cast<uintptr_t>(std::strtoull(address.c_str(), nullptr, 10));
    const bool found = id_texts.resolve(text_class);
    if (found) wuwa_privacy::new_texts.watch(reinterpret_cast<const void*>(text_class));
    spdlog::info("[WuWaUID] the game's text class is {}", found ? "known" : "not the one expected, so the player ID cannot be found");
}

void WuWaControlsComponent::find_player_ids() {
    if (!id_texts.ready()) return;
    if (!id_finder.tick(id_texts, wuwa_privacy::new_texts, GetTickCount64(), m_privacy->value() > 0, m_privacy_profile->value())) return;
    std::string list;
    for (const auto& target : id_finder.targets()) {
        if (!list.empty()) list += ',';
        list += (target.place == wuwa_privacy::Place::hud ? 'h' : 'm') + std::to_string(reinterpret_cast<uintptr_t>(target.object));
    }
    m_id_texts.publish(std::move(list));
}

bool WuWaControlsComponent::player_id_unconfirmed() const {
    return m_privacy->value() > 0 && playing_in_headset() && !m_id_hidden.confirmed.recent(GetTickCount64());
}

uint64_t WuWaControlsComponent::pose_recording_session(std::string* recording_id) noexcept {
    if (!wuwa_motion::active() || !wuwa_test::is_wuwa()) return 0;
    try {
        std::unique_lock motion_lock{wuwa_motion::mutex,std::defer_lock};
        std::unique_lock bridge_lock{m_bridge_mutex,std::defer_lock};
        if (std::try_lock(motion_lock,bridge_lock)!=-1) {++m_pose_capture_lock_misses;return 0;}
        if (!wuwa_motion::active()) return 0;
        if (m_pose_recording_id!=wuwa_motion::id) {
            m_pose_recording_id=wuwa_motion::id;
            if (++m_pose_recording_session==0) ++m_pose_recording_session;
            m_recorded_pose_pair={};
            m_next_pose_constructor_emit_ms=0;
        }
        if (recording_id) *recording_id=m_pose_recording_id;
        return m_pose_recording_session;
    } catch (...) { return 0; }
}

wuwa_pose_pair::Pose WuWaControlsComponent::sample_recorded_pose(
    const Rotator<float>* rotation, const Vector3f* position, bool doubles) noexcept {
    wuwa_pose_pair::Pose pose{};
    if (!rotation || !position) return pose;
    // Observation must not turn an unavailable pointer into a recording crash.
    __try {
        if (doubles) {
            const auto* r=reinterpret_cast<const Rotator<double>*>(rotation);
            const auto* p=reinterpret_cast<const Vector3d*>(position);
            pose.rotation={r->pitch,r->yaw,r->roll};pose.position={p->x,p->y,p->z};
        } else {
            pose.rotation={rotation->pitch,rotation->yaw,rotation->roll};
            pose.position={position->x,position->y,position->z};
        }
        pose.valid=true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { pose.valid=false; }
    if (!wuwa_pose_pair::finite(pose)) pose.valid=false;
    return pose;
}

void WuWaControlsComponent::record_pose_pair(const wuwa_pose_pair::Pair& pair) noexcept {
    if (!pair.available || !wuwa_motion::active() || !wuwa_test::is_wuwa()) return;
    try {
        std::unique_lock motion_lock{wuwa_motion::mutex,std::defer_lock};
        std::unique_lock bridge_lock{m_bridge_mutex,std::defer_lock};
        if (std::try_lock(motion_lock,bridge_lock)!=-1) {++m_pose_capture_lock_misses;return;}
        if (wuwa_motion::active() && m_pose_recording_id==wuwa_motion::id &&
            pair.scope.recording_session==m_pose_recording_session) m_recorded_pose_pair=pair;
    } catch (...) {}
}

void WuWaControlsComponent::record_rendered_view(int32_t index, const Rotator<float>* rotation, const Vector3f* position, bool doubles) {
    if (!wuwa_motion::active() || !wuwa_test::is_wuwa() || !rotation || !position || index<0 || index>=3) return;
    RecordedView view; view.index=index; view.clock_ms=GetTickCount64();
    if (doubles) {
        const auto r=reinterpret_cast<const Rotator<double>*>(rotation);
        const auto p=reinterpret_cast<const Vector3d*>(position);
        view.rotation={r->pitch,r->yaw,r->roll}; view.position={p->x,p->y,p->z};
    } else {
        view.rotation={rotation->pitch,rotation->yaw,rotation->roll}; view.position={position->x,position->y,position->z};
    }
    for (auto v : view.rotation) if (!std::isfinite(v)) return;
    for (auto v : view.position) if (!std::isfinite(v)) return;
    std::scoped_lock lock{m_bridge_mutex};
    m_recorded_views[index]=view;
}

void WuWaControlsComponent::receive(std::string_view data) {
    if (data.size() > 16384 || !wuwa_test::is_wuwa()) return;
    try {
        const auto value = nlohmann::json::parse(data);
        if (!value.is_object()) return;
        if (value.value("motion_only",false)) {
            if (wuwa_motion::active() && value.contains("motion") && value["motion"].is_object()) {
                std::string recording_id;
                const auto pose_session=pose_recording_session(&recording_id);
                if (!pose_session || recording_id.empty()) return;
                wuwa_pose_pair::Pair pose_pair{};
                bool emit_constructors=false;
                const auto motion_now=GetTickCount64();
                auto motion=value["motion"];
                const auto vr=VR::get();
                motion["world_scale"]=vr->get_world_scale();
                const auto sample=vr->get_head_and_standing_origin();
                motion["head_m"]={sample[0].x,sample[0].y,sample[0].z};
                motion["origin_m"]={sample[1].x,sample[1].y,sample[1].z};
                const auto head_rotation=glm::quat{vr->get_rotation(vr->get_hmd_index())};
                const auto offset=vr->get_rotation_offset();
                motion["head_orientation_xyzw"]={head_rotation.x,head_rotation.y,head_rotation.z,head_rotation.w};
                motion["rotation_offset_xyzw"]={offset.x,offset.y,offset.z,offset.w};
                motion["aim_method"]=static_cast<int>(vr->get_aim_method());
                motion["aim_modifies_control_rotation"]=vr->is_aim_modify_player_control_rotation_enabled();
                motion["rendered_views"]=nlohmann::json::array();
                {
                    std::scoped_lock lock{m_bridge_mutex};
                    for (const auto& view : m_recorded_views) {
                        const auto age=GetTickCount64()-view.clock_ms;
                        if (view.index>=0 && age<=250)
                            motion["rendered_views"].push_back({{"index",view.index},{"position",view.position},
                                {"rotation",view.rotation},{"clock_ms",view.clock_ms},{"age_ms",age}});
                    }
                    if (pose_session && m_recorded_pose_pair.scope.recording_session==pose_session) {
                        pose_pair=m_recorded_pose_pair;
                        if (pose_pair.available && motion_now>=m_next_pose_constructor_emit_ms) {
                            emit_constructors=true;
                        }
                    }
                }
                motion["pose_pair"]=pose_pair_json(pose_pair,motion_now,emit_constructors);
                motion["pose_capture_lock_misses_total"]=m_pose_capture_lock_misses.load();
                const bool written=wuwa_motion::append(std::move(motion),recording_id);
                if (written && emit_constructors) {
                    // Commit the cadence only for an accepted motion row: the
                    // recorder's 33 ms gate may reject this Lua callback.
                    std::scoped_lock lock{m_bridge_mutex};
                    if (m_pose_recording_id==recording_id && m_pose_recording_session==pose_session)
                        m_next_pose_constructor_emit_ms=std::max(m_next_pose_constructor_emit_ms,motion_now+200);
                }
            }
            return;
        }
        MouseState next{};
        next.active = value.value("mouse", false);
        next.utility = value.value("utility", false);
        next.buttons = value.value("buttons", 0) & 0xffff;
        next.x = std::clamp(value.value("x", 0), -32768, 32767);
        next.y = std::clamp(value.value("y", 0), -32768, 32767);
        auto status = value.value("status", std::string{});
        if (status.size() > 512) status.resize(512);
        std::scoped_lock lock{m_bridge_mutex};
        m_mouse_state = next;
        m_game_menu = value.value("menu", false);
        m_recenter_pending |= value.value("recenter", false);
        m_screenshot_pending |= value.value("screenshot", false);
        m_received = std::chrono::steady_clock::now();
        if (!status.empty()) m_script_status = std::move(status);
    } catch (...) {
        std::scoped_lock lock{m_bridge_mutex};
        m_mouse_state = {}; m_recenter_pending = m_screenshot_pending = false;
        m_game_menu = false;
    }
}

void WuWaControlsComponent::release_input() {
    m_mouse_rearm.reset();
    if (m_left_down) mouse(MOUSEEVENTF_LEFTUP);
    constexpr WORD keys[]{'W', 'S', 'A', 'D'};
    for (int i = 0; i < 4; ++i) { if (m_keys[i]) key(keys[i], false); m_keys[i] = false; }
    if (m_tab_down) key(VK_TAB, false);
    m_left_down = m_tab_down = m_utility_held = false;
    m_previous_buttons = 0;
    m_mouse_x = m_mouse_y = m_scroll = 0.0f;
}

std::string WuWaControlsComponent::PlayStationValue::get() const {
    if (status) {
        if (!owner.m_enabled->value()) return "PlayStation shortcuts paused: WuWa shortcuts disabled";
        if (VR::get()->physical_gamepad_passthrough()) return "PlayStation shortcuts paused: controller passthrough enabled";
        if (VR::get()->gamepad_slot_filter() != 0) return "PlayStation shortcuts paused: an XInput slot is selected";
        return owner.m_playstation->status();
    }
    const auto s = owner.m_playstation->snapshot();
    if (!owner.m_enabled->value() || !game_focused() || VR::get()->physical_gamepad_passthrough() ||
        VR::get()->gamepad_slot_filter() != 0 || !owner.m_playstation->active(s, GetTickCount64())) return "unavailable";
    const auto& p = s.pad;
    return "ps-v1," + std::to_string(s.generation) + "," + std::to_string(s.stamp) + "," +
        std::to_string(p.buttons) + "," + std::to_string(p.lt) + "," + std::to_string(p.rt) + "," +
        std::to_string(p.lx) + "," + std::to_string(p.ly) + "," + std::to_string(p.rx) + "," + std::to_string(p.ry);
}

void WuWaControlsComponent::advance_playstation() {
    if (!wuwa_test::is_wuwa()) return;
    if (m_enabled->value()) m_playstation->start();
    const auto s = m_playstation->snapshot(); const auto now = GetTickCount64();
    // Menu closing must work while UEVR itself is open; game_focused() excludes
    // that state intentionally for ordinary gameplay shortcuts.
    const bool window_focused = g_framework->get_window() && GetForegroundWindow() == g_framework->get_window();
    const bool active = m_enabled->value() && window_focused && !VR::get()->physical_gamepad_passthrough() &&
        VR::get()->gamepad_slot_filter() == 0 && m_playstation->active(s, now);
    if (s.generation != m_playstation_generation) { m_playstation_generation = s.generation; m_playstation_menu.reset(); }
    if (!active) {
        m_playstation_menu.reset();
        // Keep the old menu gesture fenced until its physical release. A
        // neutral second Xbox pad must not rearm the newly mapped PS chord.
        if (!wuwa_ps::recent(s.stamp, now, 250) || (s.pad.buttons & 0xc0) != 0xc0)
            wuwa_ps_hid::hid_menu_held.store(false);
        return;
    }
    wuwa_ps_hid::hid_menu_held.store((s.pad.buttons & 0xc0) == 0xc0);
    // The menu and the cards show shortcuts on the device used last (1.2.7).
    if (wuwa_ps::recent(s.stamp, now, 250) && !wuwa_ps::neutral(s.pad)) wuwa_input_activity::note_playstation(now);
    if (m_playstation_menu.update(s.pad, now, FrameworkConfig::get()->is_enable_l3_r3_toggle(),
        FrameworkConfig::get()->is_l3_r3_long_press() && !g_framework->is_drawing_ui())) {
        g_framework->set_draw_ui(!g_framework->is_drawing_ui());
    }
}

void WuWaControlsComponent::update_mouse_clip() {
    if (!wuwa_test::is_wuwa()) return;
    const auto action = wuwa_cursor_clip::update(m_mouse_clip, m_keep_mouse->value(), g_framework->get_window());
    // Logged on the first clip and the release, not on every win-back.
    static bool logged = false;
    const auto& r = m_mouse_clip.clipped;
    if (action == wuwa_cursor_clip::Action::clip && !logged) {
        logged = true;
        spdlog::info("[WuWaControls] Mouse kept in the game window ({},{} - {},{})", r.left, r.top, r.right, r.bottom);
    } else if (action == wuwa_cursor_clip::Action::release) {
        logged = false;
        spdlog::info("[WuWaControls] Mouse released from the game window; clipped again {} times so far after something reset it",
            m_mouse_clip.retaken);
    }
}

void WuWaControlsComponent::on_frame() {
    advance_playstation();
    update_mouse_clip();
    // Text drawn in another language without a translation, for test sessions and the
    // i18n check (dev/i18n/missing_report.py); written at most every 10 s, when it grew.
    static uint64_t missing_check = 0;
    if (wuwa_test::is_wuwa() && GetTickCount64() - missing_check >= 10000) {
        missing_check = GetTickCount64();
        wuwa_l10n::write_missing(Framework::get_persistent_dir("wuwa-l10n-missing.txt"));
    }
    if (wuwa_motion::active()) wuwa_test::input_watch_until=GetTickCount64()+1000;
    const auto now = std::chrono::steady_clock::now();
    const float delta = std::clamp(std::chrono::duration<float>(now - m_last_frame).count(), 0.0f, 0.05f);
    m_last_frame = now;
    settle_shortcuts();
    advance_keyboard(delta);
    MouseState state{};
    bool fresh{}, recenter{}, screenshot{};
    {
        std::scoped_lock lock{m_bridge_mutex};
        fresh = now - m_received <= std::chrono::milliseconds(250);
        if (fresh) {
            state = m_mouse_state; recenter = m_recenter_pending; screenshot = m_screenshot_pending;
        }
        m_recenter_pending = m_screenshot_pending = false;
    }
    // Recentring sends no key or click, so like the camera shortcuts it works in the background too.
    if (recenter && fresh && m_enabled->value() && pad_focused() && !VR::get()->physical_gamepad_passthrough()) {
        this->recenter(m_recenter_position->value());
    }
    if (!fresh || !m_enabled->value() || !game_focused() || VR::get()->physical_gamepad_passthrough()) {
        m_input_armed = false;
        release_input(); return;
    }
    if (!m_input_armed) {
        m_input_armed = !state.buttons && !state.utility && std::abs(state.x)<8000 && std::abs(state.y)<8000;
        release_input(); return;
    }
    if (screenshot) {
        key(VK_LWIN,true); key(VK_SNAPSHOT,true); key(VK_SNAPSHOT,false); key(VK_LWIN,false);
    }
    if (!m_mouse->value()) { release_input(); return; }
    if (state.utility) {
        if (!m_utility_held) { m_utility_begin = now; key('V', true); key('V', false); }
        if (!m_tab_down && now - m_utility_begin >= std::chrono::milliseconds(800)) { key(VK_TAB, true); m_tab_down = true; }
    } else if (m_tab_down) { key(VK_TAB, false); m_tab_down = false; }
    m_utility_held = state.utility;
    if (!state.active) {
        m_mouse_rearm.reset();
        if (m_left_down) { mouse(MOUSEEVENTF_LEFTUP); m_left_down = false; }
        constexpr WORD keys[]{'W', 'S', 'A', 'D'};
        for (int i=0; i<4; ++i) { if (m_keys[i]) key(keys[i], false); m_keys[i]=false; }
        m_previous_buttons = 0; m_mouse_x = m_mouse_y = m_scroll = 0; return;
    }
    if (!m_mouse_rearm.accept(static_cast<uint16_t>(state.buttons), state.x, state.y)) return;
    const auto axis = [](int v) { return std::abs(v) < 8000 ? 0.0f : (float)v / 32768.0f; };
    if (state.buttons & XINPUT_GAMEPAD_X) {
        m_scroll += axis(state.y) * delta * 900.0f;
        const auto amount = (int)m_scroll;
        if (amount) { mouse(MOUSEEVENTF_WHEEL, 0, 0, (DWORD)amount); m_scroll -= (float)amount; }
        m_mouse_x = m_mouse_y = 0;
    } else {
        m_scroll = 0;
        m_mouse_x += axis(state.x) * delta * 900.0f; m_mouse_y -= axis(state.y) * delta * 900.0f;
        const auto x=(int)m_mouse_x, y=(int)m_mouse_y;
        if (x || y) { mouse(MOUSEEVENTF_MOVE, x, y); m_mouse_x-=(float)x; m_mouse_y-=(float)y; }
    }
    const bool click = (state.buttons & XINPUT_GAMEPAD_A) != 0;
    if (click != m_left_down) { mouse(click ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP); m_left_down=click; }
    constexpr WORD buttons[]{XINPUT_GAMEPAD_DPAD_UP,XINPUT_GAMEPAD_DPAD_DOWN,XINPUT_GAMEPAD_DPAD_LEFT,XINPUT_GAMEPAD_DPAD_RIGHT};
    constexpr WORD keys[]{'W','S','A','D'};
    for (int i=0; i<4; ++i) { const bool held=(state.buttons & buttons[i])!=0; if (held!=m_keys[i]) key(keys[i],held); m_keys[i]=held; }
    if ((state.buttons & XINPUT_GAMEPAD_B) && !(m_previous_buttons & XINPUT_GAMEPAD_B)) { key(VK_ESCAPE,true); key(VK_ESCAPE,false); }
    m_previous_buttons=state.buttons;
}
// ---- Keyboard and mouse shortcuts (1.2.7, utility/WuWaKeyboard.hpp) ----
namespace {
IModValue* any_value(std::string_view key) {
    for (auto& mod : g_framework->get_mods()->get_mods()) if (auto* value = mod->get_value(key)) return value;
    return nullptr;
}
float value_float(std::string_view key, float fallback) {
    auto* value = any_value(key);
    if (!value) return fallback;
    const auto text = value->get();
    char* end{};
    const float f = std::strtof(text.c_str(), &end);
    return end != text.c_str() && std::isfinite(f) ? f : fallback;
}
void set_value(std::string_view key, const std::string& text) { if (auto* value = any_value(key)) value->set(text); }
// The keyboard layout of the game window's thread (the card can be drawn on another thread).
HKL game_layout() {
    const auto window = g_framework->get_window();
    return GetKeyboardLayout(window ? GetWindowThreadProcessId(window, nullptr) : 0);
}
const char* action_name(wuwa_keyboard::Action a) {
    static constexpr const char* names[]{"none", "full_or_stereo", "mono", "portal", "diorama", "blur", "hide_near", "ui",
        "recenter", "first_person", "fixed_camera", "freecam", "animation", "adjust", "pin_card", "screenshot"};
    const auto i = static_cast<size_t>(a);
    return i < std::size(names) ? names[i] : "?";
}
// The camera script carries out these, like its controller shortcuts (it keeps the camera to go back to).
bool script_action(wuwa_keyboard::Action a) {
    using A = wuwa_keyboard::Action;
    return a == A::first_person || a == A::fixed_camera || a == A::freecam || a == A::animation;
}
}

wuwa_keyboard::Context WuWaControlsComponent::keyboard_context() const {
    wuwa_keyboard::Context c;
    c.vr_choice = static_cast<uint8_t>(std::clamp<int>(m_kb_vr_key->value(), 0, 2));
    // A key message reaching the game window means it has the keyboard; posted test keys count too.
    c.shortcuts = wuwa_test::is_wuwa() && m_enabled->value() && !g_framework->is_drawing_ui();
    bool menu{}, fresh{};
    {
        std::scoped_lock lock{m_bridge_mutex};
        menu = m_game_menu;
        fresh = std::chrono::steady_clock::now() - m_received <= std::chrono::milliseconds(250);
    }
    const int mode = m_camera->value();
    const bool adjust = m_adjust.get() == "true" && m_mouse->value();
    c.flight = c.shortcuts && m_kb_flight->value() && mode == 2 && fresh && !menu && !adjust;
    c.wheel = adjust || (mode == 1 && !menu);
    return c;
}

bool WuWaControlsComponent::on_keyboard_message(UINT message, WPARAM w_param, LPARAM l_param) {
    if (!wuwa_test::is_wuwa()) return false;
    const auto now = GetTickCount64();
    switch (message) {
    case WM_KILLFOCUS:
    case WM_SETFOCUS: {
        std::scoped_lock lock{m_kb_mutex};
        m_kb.reset();
        m_kb_swallow_char = false;
        return false;
    }
    case WM_ACTIVATE:
        if (LOWORD(w_param) == WA_INACTIVE) {
            std::scoped_lock lock{m_kb_mutex};
            m_kb.reset();
            m_kb_swallow_char = false;
        }
        return false;
    // The character a swallowed key types (Windows makes it before the window sees the key).
    case WM_CHAR:
    case WM_DEADCHAR:
    case WM_SYSCHAR:
    case WM_SYSDEADCHAR: {
        const bool swallow = m_kb_swallow_char;
        m_kb_swallow_char = false;
        return swallow;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP: {
        if (static_cast<ULONG_PTR>(GetMessageExtraInfo()) == sent_by_mod) return false;
        const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
        const auto vk = static_cast<uint8_t>(w_param & 0xff);
        auto id = wuwa_keyboard::key_id(static_cast<uint32_t>(l_param));
        // A key sent by a program without a scan code: the position of its virtual key on this layout.
        if ((id & 0xff) == 0) id = static_cast<uint16_t>(MapVirtualKeyExW(vk, MAPVK_VK_TO_VSC, game_layout()) & 0xff);
        const bool repeat = down && (l_param & (1 << 30)) != 0;
        const auto c = keyboard_context();
        wuwa_keyboard::Result r;
        {
            std::scoped_lock lock{m_kb_mutex};
            const bool before = m_kb.vr_held();
            r = m_kb.key(id, vk, down, repeat, c);
            if (!before && m_kb.vr_held()) m_kb_vr_since = now;
        }
        if (down) wuwa_input_activity::note_keyboard(now);
        m_kb_swallow_char = down && r.swallow;
        if (r.action != wuwa_keyboard::Action::none)
            spdlog::info("[WuWaKeys] VR key + {} -> {}", static_cast<char>(vk), action_name(r.action));
        return r.swallow;
    }
    case WM_MOUSEWHEEL: {
        const auto c = keyboard_context();
        std::scoped_lock lock{m_kb_mutex};
        return m_kb.wheel(GET_WHEEL_DELTA_WPARAM(w_param), c);
    }
    case WM_INPUT: {
        if (GET_RAWINPUT_CODE_WPARAM(w_param) != RIM_INPUT) return false;
        RAWINPUT raw{};
        UINT size = sizeof(raw);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(l_param), RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1) ||
            raw.header.dwType != RIM_TYPEMOUSE) return false;
        const auto& m = raw.data.mouse;
        // Moves sent by the controller mouse mode, and absolute pointers (pen, remote desktop), are not looks.
        if (m.ulExtraInformation == sent_by_mod || (m.usFlags & MOUSE_MOVE_ABSOLUTE)) return false;
        if (m.lLastX || m.lLastY) wuwa_input_activity::note_keyboard(now);
        const auto c = keyboard_context();
        std::scoped_lock lock{m_kb_mutex};
        return m_kb.mouse(m.lLastX, m.lLastY, m.usButtonFlags != 0, c);
    }
    default:
        return false;
    }
}

std::string WuWaControlsComponent::KeyboardValue::get() const {
    const bool flying = owner.keyboard_context().flight;
    using A = wuwa_keyboard::Action;
    std::scoped_lock lock{owner.m_kb_mutex};
    const auto& k = owner.m_kb;
    const unsigned flags = (k.vr_held() ? 1u : 0u) | (flying ? 2u : 0u);
    char text[160]{};
    std::snprintf(text, sizeof(text), "kb1,%u,%u,%u,%lld,%lld,%u,%u,%u,%u", k.generation(), flags,
        static_cast<unsigned>(k.flight()), k.mouse_x(), k.mouse_y(), k.presses(A::freecam), k.presses(A::first_person),
        k.presses(A::fixed_camera), k.presses(A::animation));
    return text;
}

bool WuWaControlsComponent::keyboard_in_use() const {
    return m_kb_vr_key->value() != 0 && wuwa_input_activity::keyboard_last();
}

std::string WuWaControlsComponent::vr_key_name() const {
    const int choice = m_kb_vr_key->value();
    if (choice == 2) return wuwa_l10n::text(N_("Right Ctrl"));
    if (choice != 1) return {};
    // What the key types on this layout: ` (US, UK), ^ (German), the squared sign (French)...
    const auto layout = game_layout();
    const UINT vk = MapVirtualKeyExW(0x29, MAPVK_VSC_TO_VK, layout);
    const wchar_t ch = static_cast<wchar_t>(MapVirtualKeyExW(vk, MAPVK_VK_TO_CHAR, layout) & 0xffff);
    if (ch > 32) {
        char utf8[8]{};
        const int n = WideCharToMultiByte(CP_UTF8, 0, &ch, 1, utf8, sizeof(utf8) - 1, nullptr, nullptr);
        if (n > 0) return std::string(utf8, n);
    }
    return "`";
}

void WuWaControlsComponent::update_key_names() const {
    static HKL named{};
    static int choice = -1;
    const auto layout = game_layout();
    if (layout == named && choice == m_kb_vr_key->value()) return;
    named = layout;
    choice = m_kb_vr_key->value();
    // The freecam keys by position: W A S D, or Z Q S D on AZERTY.
    std::array<std::string, 4> move{"W", "A", "S", "D"};
    constexpr UINT positions[]{0x11, 0x1e, 0x1f, 0x20};
    for (size_t i = 0; i < move.size(); ++i) {
        const UINT vk = MapVirtualKeyExW(positions[i], MAPVK_VSC_TO_VK, layout);
        if (vk >= 'A' && vk <= 'Z') move[i] = std::string(1, static_cast<char>(vk));
    }
    wuwa_sheet::set_key_names(vr_key_name(), move);
    // The 3D keyboard (menu help strip, cards): what each key prints on this layout, and where the letters and
    // digits of the VR key chords are (they go by letter, so on AZERTY the A key is where Q is on QWERTY).
    wuwa_pad3d::vr_key_label = vr_key_name();
    wuwa_pad3d::vr_key_scan = m_kb_vr_key->value() == 2 ? 0x11d : 0x29;
    for (UINT scan = 1; scan < wuwa_pad3d::printed.size(); ++scan) {
        const UINT vk = MapVirtualKeyExW(scan, MAPVK_VSC_TO_VK, layout);
        const wchar_t ch = vk ? static_cast<wchar_t>(MapVirtualKeyExW(vk, MAPVK_VK_TO_CHAR, layout) & 0xffff) : 0;
        std::string name;
        if (ch > 32) {
            char utf8[8]{};
            const int n = WideCharToMultiByte(CP_UTF8, 0, &ch, 1, utf8, sizeof(utf8) - 1, nullptr, nullptr);
            if (n > 0) name.assign(utf8, n);
        }
        wuwa_pad3d::printed[scan] = name;
    }
    for (char c = '0'; c <= 'Z'; ++c) {
        if (c > '9' && c < 'A') continue;
        wuwa_pad3d::scan_for[static_cast<unsigned char>(c)] = static_cast<std::uint16_t>(MapVirtualKeyExW(c, MAPVK_VK_TO_VSC, layout) & 0xff);
    }
}

void WuWaControlsComponent::set_adjustment(bool on) {
    const bool next = on && m_mouse->value();
    if (m_adjust.value() == next) return;
    m_adjust.value() = next;
    if (!next) { release_input(); m_input_armed = false; }
    spdlog::info("[WuWaControls] HUD / mouse mode {}", next ? "on" : "off");
}

void WuWaControlsComponent::run_keyboard_action(wuwa_keyboard::Action action) {
    using A = wuwa_keyboard::Action;
    auto& vr = VR::get();
    bool menu{};
    {
        std::scoped_lock lock{m_bridge_mutex};
        menu = m_game_menu;
    }
    switch (action) {
    case A::full_or_stereo: {
        // As LT + RT, then click R3: either screen goes to full VR, full VR to the stereo screen.
        const bool screen = vr->is_using_mono_theatre() || vr->is_using_2d_screen();
        vr->set_mono_theatre_manually(false);
        vr->set_stereo_screen_manually(!screen);
        m_kb_mono_return = -1;
        spdlog::info("[WuWaView] keyboard -> {}", screen ? "full VR" : "stereo screen");
        break;
    }
    case A::mono: {
        // As LT + RT, then hold R3: mono theatre, and back to the view it was entered from.
        if (vr->is_using_mono_theatre()) {
            const bool stereo = m_kb_mono_return == 1;
            vr->set_mono_theatre_manually(false);
            vr->set_stereo_screen_manually(stereo);
            spdlog::info("[WuWaView] keyboard -> {}", stereo ? "stereo screen" : "full VR");
        } else {
            m_kb_mono_return = vr->is_using_2d_screen() ? 1 : 0;
            vr->set_mono_theatre_manually(true);
            spdlog::info("[WuWaView] keyboard -> mono theatre");
        }
        break;
    }
    case A::portal: set_value("WindowMode_Enabled", setting_on("WindowMode_Enabled") ? "false" : "true"); break;
    // As L3 + RT: not in a game menu.
    case A::diorama: if (!menu) vr->set_diorama_enabled(!vr->is_diorama_enabled()); break;
    case A::blur: m_stereo_dof->value() = !m_stereo_dof->value(); break;
    case A::hide_near: m_hide_near->value() = !m_hide_near->value(); break;
    case A::ui: set_value("VR_EnableGUI", vr->is_gui_enabled() ? "false" : "true"); break;
    case A::recenter: recenter(m_recenter_position->value()); break;
    case A::adjust: set_adjustment(!m_adjust.value()); break;
    case A::pin_card: m_pin_card->value() = !m_pin_card->value(); break;
    case A::screenshot: key(VK_LWIN, true); key(VK_SNAPSHOT, true); key(VK_SNAPSHOT, false); key(VK_LWIN, false); break;
    default: break;
    }
}

// Settings can change from anywhere: this menu, UEVR's, a reset, a loaded profile. Two shortcuts never keep one button.
void WuWaControlsComponent::settle_shortcuts() {
    const auto settle = [](auto& places, auto& swapper) {
        std::remove_cvref_t<decltype(swapper.now())> values{};
        for (size_t i = 0; i < places.size(); ++i) values[i] = places[i]->value();
        const bool moved = swapper.settle(values, wuwa_shortcut_keys::choices());
        for (size_t i = 0; i < places.size(); ++i) if (places[i]->value() != values[i]) places[i]->value() = values[i];
        return moved;
    };
    const bool pad = settle(m_pad_places, m_pad_swapper), keys = settle(m_key_places, m_key_swapper);
    if (!pad && !keys) return;
    const wuwa_shortcut_keys::InUse now{m_pad_swapper.now(), m_key_swapper.now()};
    wuwa_shortcut_keys::use(now);
    std::array<uint8_t, wuwa_keyboard::action_count> codes{};
    std::string names;
    for (size_t i = 0; i < now.on_keyboard.size(); ++i) {
        codes[i + 1] = static_cast<uint8_t>(wuwa_shortcut_keys::keys[now.on_keyboard[i]]);
        names += static_cast<char>(codes[i + 1]);
    }
    if (keys) {
        std::scoped_lock lock{m_kb_mutex};
        m_kb.set_keys(codes);
    }
    if (wuwa_shortcut_keys::moved() || wuwa_shortcut_keys::revision() > 1)
        spdlog::info("[WuWa] Shortcuts: controller {}, keyboard {}", wuwa_shortcut_keys::for_script(now).empty() ? "as shipped" : wuwa_shortcut_keys::for_script(now), names);
}

void WuWaControlsComponent::advance_keyboard(float delta) {
    std::array<uint32_t, wuwa_keyboard::action_count> presses{};
    uint32_t chords{};
    long long wheel{};
    {
        std::scoped_lock lock{m_kb_mutex};
        for (int i = 0; i < wuwa_keyboard::action_count; ++i) presses[i] = m_kb.presses(static_cast<wuwa_keyboard::Action>(i));
        chords = m_kb.vr_held() ? m_kb.chords() : 0u;
        wheel = m_kb.wheel_total();
    }
    for (int i = 1; i < wuwa_keyboard::action_count; ++i) {
        const auto action = static_cast<wuwa_keyboard::Action>(i);
        const uint32_t count = presses[i] - m_kb_done[i];
        m_kb_done[i] = presses[i];
        if (script_action(action)) continue;
        // Toggles pressed twice between two frames end where they began.
        for (uint32_t n = 0; n < (std::min)(count, 4u); ++n) run_keyboard_action(action);
    }
    bool menu{};
    {
        std::scoped_lock lock{m_bridge_mutex};
        menu = m_game_menu;
    }
    const int mode = m_camera->value();
    const bool adjust = m_adjust.value() && m_mouse->value();
    // The VR key + wheel: HUD nearer / farther in HUD / mouse mode, else the fixed camera closer / farther.
    // Wheel up (away from you) brings it nearer, as LT does.
    const float steps = static_cast<float>(wheel - m_kb_wheel_done) / WHEEL_DELTA;
    m_kb_wheel_done = wheel;
    if (steps != 0.0f) {
        m_kb_wheel_lit.store(GetTickCount64());
        if (adjust) {
            set_value("UI_Distance", std::to_string(std::clamp(value_float("UI_Distance", 2.0f) - steps * 0.1f, 0.5f, 10.0f)));
        } else if (mode == 1 && !menu) {
            m_fixed_distance->value() = std::clamp(m_fixed_distance->value() - steps * 20.0f, -100.0f, 1500.0f);
        }
    }
    // The VR key + E / Q: HUD up / down in HUD / mouse mode, else the camera up / down in first person and the
    // fixed camera (E + Q: its default height again). In the game camera they nudge story shots (StoryValue).
    const bool up = (chords & wuwa_keyboard::State::up_bit) != 0, down = (chords & wuwa_keyboard::State::down_bit) != 0;
    if (adjust) {
        if (up != down)
            set_value("UI_Y_Offset", std::to_string(std::clamp(value_float("UI_Y_Offset", 0.0f) + (up ? 0.5f : -0.5f) * delta, -10.0f, 10.0f)));
    } else if (!menu && (mode == 1 || mode == 3)) {
        auto& height = mode == 3 ? m_fp_up->value() : m_fixed_height->value();
        const float fallback = mode == 3 ? 0.0f : 30.0f, highest = mode == 3 ? 100.0f : 400.0f, speed = mode == 3 ? 15.0f : 60.0f;
        if (up && down) {
            if (!m_kb_reset_held) height = fallback;
        } else if (up != down) {
            height = std::clamp(height + (up ? speed : -speed) * delta, -100.0f, highest);
        }
    }
    m_kb_reset_held = up && down;
}

void WuWaControlsComponent::recenter(bool reset_position) {
    const auto& vr=VR::get();
    if (!vr->is_hmd_active()) return;
    const auto head=vr->get_position(0);
    if (!std::isfinite(head.x) || !std::isfinite(head.y) || !std::isfinite(head.z)) return;
    if (reset_position) vr->set_standing_origin(head);
    vr->recenter_view(); vr->recenter_horizon(); WindowMode::get()->request_recenter();
}
} // namespace vrmod
