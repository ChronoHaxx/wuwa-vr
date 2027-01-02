#define NOMINMAX

#include <filesystem>
#include <fstream>
#include <cmath>
#include <nlohmann/json.hpp>

#include <utility/Config.hpp>
#include <utility/String.hpp>

#include <sdk/CVar.hpp>
#include <sdk/threading/GameThreadWorker.hpp>
#include <sdk/ConsoleManager.hpp>
#include <sdk/UGameplayStatics.hpp>
#include <sdk/UEngine.hpp>
#include <sdk/APlayerController.hpp>
#include <sdk/APawn.hpp>

#include "Framework.hpp"
#include "mods/VR.hpp"

#include "CVarManager.hpp"
#include "utility/WuWaTestControl.hpp"
#include "utility/WuWaClvRefresh.hpp"
#include "utility/WuWaSceneCache.hpp"
#include "utility/WuWaMirrorSwitch.hpp"
#include "utility/WuWaTerrainLod.hpp"
#include "utility/WuWaViewDetail.hpp"
#include "utility/WuWaRunMarker.hpp"
#include "utility/WuWaTreadmillApp.hpp"
#include "utility/WuWaSettingsFile.hpp"

#include <tracy/Tracy.hpp>

namespace {
// WuWa: screen-space ambient occlusion shades the two eyes differently with the headset's
// off-centre eye frustums (rocks, hills, roofs; Lelouche, 9 Oct 2026). It stays off unless
// the player chooses it (WuWaStereo_AmbientOcclusion); while it is on, OpenXR renders
// symmetric frustums (VR::get_effective_horizontal_projection_override), which makes the
// eyes agree. r.AmbientOcclusionLevels 0 is off; turning it back on restores the value it
// had. A value frozen in the cvar list wins. Returns whether AO renders after this tick (the
// cvar is non-zero), or nothing while the cvar is unavailable. Game thread.
std::optional<int> g_wuwa_ao_before{};

std::optional<bool> wuwa_ambient_occlusion(bool on, bool frozen_by_player) {
    auto data = sdk::find_cvar_data_cached(L"Engine", L"r.AmbientOcclusionLevels");
    if (!data) return std::nullopt;
    auto* value = data->get<int>();
    if (value == nullptr) return std::nullopt;
    if (frozen_by_player) return value->get() != 0;
    const int current = value->get();
    if (!on) {
        if (current == 0) return false;
        if (!g_wuwa_ao_before) {
            g_wuwa_ao_before = current;
            SPDLOG_INFO("[WuWa] Ambient occlusion off (r.AmbientOcclusionLevels {} -> 0)", current);
        }
        value->set(0);
    } else if (g_wuwa_ao_before) {
        if (current == 0) value->set(*g_wuwa_ao_before);
        SPDLOG_INFO("[WuWa] Ambient occlusion on again (r.AmbientOcclusionLevels {}); symmetric eye projection while on",
            *g_wuwa_ao_before);
        g_wuwa_ao_before.reset();
    }
    return value->get() != 0;
}
}

constexpr std::string_view cvars_standard_txt_name = "cvars_standard.txt";
constexpr std::string_view cvars_data_txt_name = "cvars_data.txt";
constexpr std::string_view user_script_txt_name = "user_script.txt";

CVarManager::CVarManager() {
    ZoneScopedN(__FUNCTION__);

    m_displayed_cvars.insert(m_displayed_cvars.end(), s_default_standard_cvars.begin(), s_default_standard_cvars.end());
    m_displayed_cvars.insert(m_displayed_cvars.end(), s_default_data_cvars.begin(), s_default_data_cvars.end());

    // Sort first by name, then by bool/int/float type. Bools get displayed first.
    std::sort(m_displayed_cvars.begin(), m_displayed_cvars.end(), [](const auto& a, const auto& b) {
        return a->get_name() < b->get_name();
    });

    std::sort(m_displayed_cvars.begin(), m_displayed_cvars.end(), [](const auto& a, const auto& b) {
        return (int)a->get_type() < (int)b->get_type();
    });

    m_all_cvars.insert(m_all_cvars.end(), m_displayed_cvars.begin(), m_displayed_cvars.end());

    // set m_hzbo (shared ptr) to the r.HZBOcclusion cvar in m_all_cvars
    for (auto& cvar : m_all_cvars) {
        if (cvar->get_name() == L"r.HZBOcclusion") {
            m_hzbo = cvar;
            break;
        }
    }
}

CVarManager::~CVarManager() {
    ZoneScopedN(__FUNCTION__);

    /*for (auto& cvar : m_cvars) {
        cvar->save();
    }*/
}

void CVarManager::spawn_console() {
    if (m_native_console_spawned) {
        return;
    }

    // Find Engine object and add the Console
    const auto engine = sdk::UGameEngine::get();

    if (engine != nullptr) {
        const auto console_class = engine->get_property<sdk::UClass*>(L"ConsoleClass");
        auto game_viewport = engine->get_property<sdk::UObject*>(L"GameViewport");

        if (console_class != nullptr && game_viewport != nullptr) {
            const auto console = sdk::UGameplayStatics::get()->spawn_object(console_class, game_viewport);

            if (console != nullptr) {
                game_viewport->get_property<sdk::UObject*>(L"ViewportConsole") = console;
                m_native_console_spawned = true;
            }
        }
    }
}

void CVarManager::on_pre_engine_tick(sdk::UGameEngine* engine, float delta) {
    ZoneScopedN(__FUNCTION__);

    for (auto& cvar : m_all_cvars) {
        cvar->update();
        cvar->freeze();
    }

    if (m_should_execute_console_script) {
        execute_console_script(engine, user_script_txt_name.data());
        m_should_execute_console_script = false;
    }

    if (wuwa_test::is_wuwa()) wuwa_clv::tick(VR::get()->get_wuwa_controls().refill_far_lighting());
    if (wuwa_test::is_wuwa()) wuwa_scene_cache::tick();
    if (wuwa_test::is_wuwa()) {
        const auto& vr = VR::get();
        wuwa_mirror_switch::tick(vr->corrects_wuwa_mirrors(), vr->get_wuwa_controls().character_screen_active());
    }
    if (wuwa_test::is_wuwa()) {
        auto& controls = VR::get()->get_wuwa_controls();
        wuwa_treadmill::poll();
        wuwa_run::tick(Framework::get_persistent_dir(), controls.automatic_runs(), [](double& x, double& y, double& z) {
            const auto engine = sdk::UEngine::get();
            const auto world = engine != nullptr ? engine->get_world() : nullptr;
            const auto statics = world != nullptr ? sdk::UGameplayStatics::get() : nullptr;
            const auto controller = statics != nullptr ? statics->get_player_controller(world, 0) : nullptr;
            const auto pawn = controller != nullptr ? controller->get_acknowledged_pawn() : nullptr;
            if (pawn == nullptr) return false;
            const auto at = pawn->get_actor_location();
            x = at.x; y = at.y; z = at.z;
            return true;
        });
        bool ao_frozen = false;
        for (const auto& cvar : m_all_cvars) {
            if (cvar->get_name() == L"r.AmbientOcclusionLevels") { ao_frozen = cvar->is_frozen(); break; }
        }
        const bool ao = wuwa_ambient_occlusion(controls.ambient_occlusion(), ao_frozen).value_or(controls.ambient_occlusion());
        if (ao != controls.ambient_occlusion_rendering()) {
            controls.set_ambient_occlusion_rendering(ao);
            SPDLOG_INFO("[WuWa] Ambient occlusion {}: eye projection {}{}", ao ? "renders" : "off",
                ao ? "symmetric" : "as configured", ao_frozen ? " (r.AmbientOcclusionLevels frozen in the cvar list)" : "");
        }
    }
    if (wuwa_test::is_wuwa()) {
        const auto vr = VR::get();
        const auto runtime = vr->get_runtime();
        const bool eligible = runtime != nullptr && runtime->ready() && vr->is_hmd_active() &&
            !vr->is_using_afr() && !vr->is_stereo_emulation_enabled() && !vr->is_using_2d_screen();
        const bool conflict = wuwa_test::console_lease.var != nullptr || wuwa_test::graphics_lease.spec != nullptr ||
            wuwa_projection_test::lease.status(GetTickCount64()).active;
        wuwa_rim::tick(vr->get_wuwa_controls().suppress_npc_rim(), eligible, conflict);
        wuwa_terrain_lod::tick(vr->get_wuwa_controls().full_terrain_detail(), eligible, conflict);
        const auto frozen = [this](const wchar_t* name) {
            return std::any_of(m_all_cvars.begin(), m_all_cvars.end(), [name](const auto& cvar) {
                return cvar->get_name() == name && cvar->is_frozen();
            });
        };
        wuwa_view_detail::distance.tick(vr->get_wuwa_controls().flat_detail_distance(),
            eligible && !frozen(wuwa_view_detail::distance.wname), conflict, [&](float game) -> std::optional<float> {
                float p00{}, p11{};
                {
                    std::shared_lock lock{runtime->pose_mtx}; // OpenXR::update_matrices writes them under this one.
                    for (const auto& eye : runtime->projections) {
                        p00 = (std::max)(p00, std::abs(eye[0][0])); p11 = (std::max)(p11, std::abs(eye[1][1]));
                    }
                }
                const auto ratio = wuwa_view_detail::size_ratio(p00, p11);
                return ratio ? std::optional<float>{game * *ratio} : std::nullopt;
            });
        // The screens too: they render the same two views, or one view through the same renderer.
        const bool own_history = runtime != nullptr && runtime->ready() && vr->is_hmd_active() &&
            !vr->is_stereo_emulation_enabled() && vr->is_native_stereo_fix_enabled();
        wuwa_view_detail::hidden_check.tick(vr->get_wuwa_controls().steady_objects(),
            own_history && !frozen(wuwa_view_detail::hidden_check.wname), conflict,
            [](float) -> std::optional<float> { return 1.f; });
        // Only where the shadow store is the reviewed 4.0 one; the same option as the second eye's timing.
        wuwa_view_detail::shadow_centres.tick(vr->get_wuwa_controls().sync_eye_shadows(),
            own_history && wuwa_shadow_follow::install_result.load() == 1 && !frozen(wuwa_view_detail::shadow_centres.wname), conflict,
            [](float) -> std::optional<float> { return 0.f; });
    }

    wuwa_test::process_test_request(Framework::get_persistent_dir(), [this](const wchar_t* name) {
        return std::any_of(m_all_cvars.begin(), m_all_cvars.end(), [name](const auto& cvar) {
            return cvar->get_name() == name && cvar->is_frozen();
        });
    }, [] {
        // Sample only when the existing two-second status heartbeat is written.
        // No game-camera pointer reads, origin reset, or saved-setting writes.
        const auto vr = VR::get();
        const auto runtime = vr->get_runtime();
        nlohmann::json camera{
            {"world_scale", vr->get_world_scale()},
            {"effective_world_units_per_metre", vr->get_world_to_meters()},
            {"offset_forward_right_up", {vr->get_camera_forward_offset(),
                vr->get_camera_right_offset(), vr->get_camera_up_offset()}},
            {"tracking_ready", runtime->ready() && runtime->got_first_valid_poses},
            {"sample_valid", false}};
        camera["controls"] = vr->get_wuwa_controls().diagnostic_status();
        if (!camera["tracking_ready"].get<bool>()) return camera;
        const auto sample = vr->get_head_and_standing_origin();
        const auto& head = sample[0];
        const auto& origin = sample[1];
        const auto finite = [](const auto& v) {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        };
        if (!finite(head) || !finite(origin) || head.w != 1.0f) return camera;
        camera["sample_valid"] = true;
        camera["head_m"] = {head.x, head.y, head.z};
        camera["standing_origin_m"] = {origin.x, origin.y, origin.z};
        const auto delta = head - origin;
        camera["head_from_origin_m"] = {delta.x, delta.y, delta.z};
        // Tracking-space vector before the game's camera rotation is applied.
        const auto scaled = delta * vr->get_world_to_meters();
        camera["scaled_tracking_delta_world_units"] = {scaled.x, scaled.y, scaled.z};
        return camera;
    }, [] {
        // Saved config is stale during live changes. Capture only these known
        // UEVR values so comparisons can be attributed without guessing.
        nlohmann::json options = nlohmann::json::object();
        for (const auto name : {"VR_WuWaForwardWindowFocus", "VR_WuWaGamepadPassthrough", "VR_WuWaGamepadSlot",
                "VR_WuWaFocusedMotionInput", "VR_ControllersAllowed", "VR_FocusOnGamepadReconnect",
                "VR_WuWaLguiRedirect", "VR_WuWaLguiMenuRedirect", "VR_WuWaUiWindowSize", "VR_WuWaUiStoryWindowSize", "VR_WuWaUiCharacterTall", "VR_WuWaNativeFrameTiming", "VR_WuWaScreenWait", "VR_WuWaScreenNextFrame", "VR_WuWaWorldLabelsStereo",
                "VR_WuWaDioramaScale", "VR_WuWaDioramaForwardOffset", "VR_WuWaDioramaRightOffset", "VR_WuWaDioramaUpOffset",
                "VR_WuWaPlanarEyeParameters", "VR_WuWaGodRayFix", "WuWaStereo_FlatDetailDistance", "WuWaStereo_SteadyObjects", "WuWaStereo_SyncEyeShadows", "VR_WuWaStereoTranslucency",
                "VR_WuWaHideKuroReflections", "VR_WuWaStereoBasePose", "WuWaStereo_SuppressNpcRim", "WuWaStereo_FullTerrainDetail", "WuWaStereo_HideCutsceneBars",
                "VR_RenderingMethod", "VR_ExtremeCompatibilityMode",
                "VR_NativeStereoFix", "VR_HorizontalProjectionOverride", "VR_VerticalProjectionOverride",
                "VR_GrowRectangleForProjectionCropping", "VR_2DScreenMode", "VR_MonoTheatreMode", "VR_CinematicFramingFix",
                "VR_AutoCinema", "VR_AutoStoryPresentation", "VR_AutoPicturePresentation", "WuWaControls_AutoCinemaStatus",
                "WuWaControls_EffectiveMonoTheatre", "WuWaControls_EffectiveScreen",
                "WuWaControls_ResetHudAspect", "WuWaControls_HudAspectStatus", "VR_EnableGUI", "UI_X_Offset", "UI_Y_Offset",
                "UI_Distance", "UI_Size", "UI_WuWaHudShape", "UI_FollowView", "WuWaControls_Enabled",
                "WuWaControls_MouseAssist", "WuWaControls_AutoMouseMenus", "WuWaControls_AdjustMode", "WuWaControls_WarnHiddenUI",
                "WuWaControls_CameraMode", "WuWaControls_LensMatch", "WuWaControls_LensNearest", "WuWaControls_CloseUpNearClip", "WuWaControls_HideNearCharacters", "WuWaStereo_DepthOfField", "WuWaStereo_DepthOfFieldSource", "WuWaStereo_DepthOfFieldStrength", "WuWaStereo_EyeEffects", "WuWaControls_LensSubject", "WuWaStereo_DepthOfFieldStrengthFullVR", "WuWaControls_LensFollow", "WuWaSteps_ShowCard", "UI_WuWaMenuYaw", "UI_WuWaMenuPitch", "UI_WuWaMenuYawScreen", "UI_WuWaMenuPitchScreen", "UI_WuWaMenuScreenLow",
                "VR_WuWaScreenLens", "VR_WuWaScreenDepth", "WuWaPrivacy_Mode", "WuWaControls_MeshMode", "WuWaControls_FirstForward",
                "WuWaControls_FirstRight", "WuWaControls_FirstUp", "WuWaControls_FirstMotion", "WuWaControls_FullFollowLook", "WuWaControls_FollowHeadAnimation", "WuWaControls_LateHeadUpdate",
                "VR_AimMethod", "VR_AimModifyPlayerControlRotation", "VR_DecoupledPitch",
                "WuWaControls_KeepCameraOnFocusLoss", "WuWaControls_KeepMouseInWindow", "WuWaControls_RecenterPosition", "WuWaControls_Cards",
                "WuWaControls_FreeStyle", "WuWaControls_DroneResponse", "WuWaControls_PlaneSpeed", "WuWaControls_FlightRoll",
                "WuWaControls_AcroThrottle", "WuWaControls_AcroRate", "WuWaControls_AcroYawRate", "WuWaControls_AcroExpo",
                "WuWaControls_AcroThrust", "WuWaControls_AcroDrag", "WuWaControls_AcroTilt", "WuWaControls_AcroInvertPitch",
                "WuWaControls_FreeCollision", "WuWaControls_CollisionComplex", "WuWaControls_CollisionRadius",
                "WuWaControls_LevelFirstPerson", "WuWaControls_PinCard", "WuWaControls_CardWidth",
                "WuWaControls_CardBelow", "WuWaControls_CardDistance", "WuWaControls_ViewHints",
                "WuWaStereo_AmbientOcclusion", "WuWaControls_PadMap", "WuWaRun_Auto", "VR_WuWaVRControllerSlot", "VR_WuWaVRControllerStyle"}) {
            if (const auto value = VR::get()->get_value(name)) options[name] = value->get();
        }
        return options;
    }, [] {
        const auto vr = VR::get();
        const auto runtime = vr->get_runtime();
        return wuwa_projection_test::Base{
            vr->get_effective_horizontal_projection_override(), vr->get_vertical_projection_override(),
            vr->should_grow_rectangle_for_projection_cropping(), vr->is_using_2d_screen(),
            runtime != nullptr && runtime->is_openxr(),
            !vr->is_using_afr() && !vr->is_stereo_emulation_enabled(),
            runtime != nullptr && runtime->ready(), vr->is_native_stereo_fix_enabled(),
            reinterpret_cast<uintptr_t>(runtime)};
    });
}

void CVarManager::on_draw_ui() {
    ZoneScopedN(__FUNCTION__);

    ImGui::SetNextItemOpen(true, ImGuiCond_::ImGuiCond_Once);
    if (ImGui::TreeNode("CVars")) {
        ImGui::TextWrapped("Note: Any changes here will be frozen.");

        uint32_t frozen_cvars = 0;

        for (auto& cvar : m_all_cvars) {
            if (cvar->is_frozen()) {
                ++frozen_cvars;
            }
        }

        ImGui::TextWrapped("Frozen CVars: %i", frozen_cvars);

        ImGui::Checkbox("Display Console", &m_wants_display_console);
        
        if (!m_native_console_spawned) {
            if (ImGui::Button("Spawn Native Console")) {
                spawn_console();
            }
        }

        if (ImGui::Button("Dump All CVars")) {
            GameThreadWorker::get().enqueue([this]() {
                dump_commands();
            });
        }

        ImGui::SameLine();

        if (ImGui::Button("Clear Frozen CVars")) {
            for (auto& cvar : m_all_cvars) {
                cvar->unfreeze();
            }

            wuwa_settings_file::finish(); // a save still waiting would bring the file back
            const auto cvars_txt = Framework::get_persistent_dir(cvars_standard_txt_name.data());

            try {
                if (std::filesystem::exists(cvars_txt)) {
                    std::filesystem::remove(cvars_txt);
                }
            } catch (const std::exception& e) {
                spdlog::error("Failed to remove {}: {}", cvars_standard_txt_name.data(), e.what());
            }

            const auto cvars_data_txt = Framework::get_persistent_dir(cvars_data_txt_name.data());

            try {
                if (std::filesystem::exists(cvars_data_txt)) {
                    std::filesystem::remove(cvars_data_txt);
                }
            } catch (const std::exception& e) {
                spdlog::error("Failed to remove {}: {}", cvars_data_txt_name.data(), e.what());
            }
        }
        
        for (auto& cvar : m_displayed_cvars) {
            cvar->draw_ui();
        }

        ImGui::TreePop();
    }
}

void CVarManager::on_frame() {
    if (m_wants_display_console) {
        display_console();
    }
}

void CVarManager::on_config_load(const utility::Config& cfg, bool set_defaults) {
    ZoneScopedN(__FUNCTION__);
    wuwa_projection_test::lease.reset();

    for (auto& cvar : m_all_cvars) {
        cvar->load(set_defaults);
    }

    // TODO: Add arbitrary cvars from the other configs the user can add.

    // calling UEngine::exec here causes a crash, defer to on_pre_engine_tick()
    if (!set_defaults) {
        m_should_execute_console_script = true;
    }
}

void CVarManager::dump_commands() {
    const auto console_manager = sdk::FConsoleManager::get();

    if (console_manager == nullptr) {
        return;
    }

    nlohmann::json json;

    for (auto obj : console_manager->get_console_objects()) {
        if (obj.value == nullptr || obj.key == nullptr || IsBadReadPtr(obj.key, sizeof(wchar_t))) {
            continue;
        }

        auto& entry = json[utility::narrow(obj.key)];
        
        entry["description"] = "";
        //entry["address"] = (std::stringstream{} << std::hex << (uintptr_t)obj.value).str();
        //entry["vtable"] = (std::stringstream{} << std::hex << *(uintptr_t*)obj.value).str();

        bool is_command = false;

        try {
            is_command = obj.value->AsCommand() != nullptr;
            if (is_command) {
                entry["command"] = true;
            } else {
                entry["value"] = ((sdk::IConsoleVariable*)obj.value)->GetFloat();
            }
        } catch(...) {
            SPDLOG_WARN("Failed to check if CVar is a command: {}", utility::narrow(obj.key));
        }

        const auto help_string = obj.value->GetHelp();

        if (help_string != nullptr && !IsBadReadPtr(help_string, sizeof(wchar_t))) {
            try {
                SPDLOG_INFO("Found CVar: {} {}", utility::narrow(obj.key), utility::narrow(help_string));
                entry["description"] = utility::narrow(help_string);
            } catch(...) {

            }
        }
        
        SPDLOG_INFO("Found CVar: {}", utility::narrow(obj.key));
    }

    const auto persistent_dir = g_framework->get_persistent_dir();

    // Dump all CVars to a JSON file.
    std::ofstream file(persistent_dir / "cvardump.json");

    if (file.is_open()) {
        file << json.dump(4);
        file.close();

        SPDLOG_INFO("Dumped CVars to {}", (persistent_dir / "cvardump.json").string());
    }
}

// Use ImGui to display a homebrew console.
void CVarManager::display_console() {
    if (!g_framework->is_drawing_ui()) {
        return;
    }

    bool open = true;

    ImGui::SetNextWindowSize(ImVec2(800, 512), ImGuiCond_::ImGuiCond_Once);
    if (ImGui::Begin("UEVRConsole", &open)) {
        const auto console_manager = sdk::FConsoleManager::get();

        if (console_manager == nullptr) {
            ImGui::TextWrapped("Failed to get FConsoleManager.");
            ImGui::End();
            return;
        }


        ImGui::TextWrapped("Note: This is a homebrew console. It is not the same as the in-game console.");

        ImGui::Separator();

        ImGui::Text("> ");
        ImGui::SameLine();

        ImGui::PushItemWidth(-1);

        std::scoped_lock _{m_console.autocomplete_mutex};

        // Do a preliminary parse of the input buffer to see if we can autocomplete.
        {
            const auto entire_command = std::string_view{ m_console.input_buffer.data() };

            if (entire_command != m_console.last_parsed_buffer) {
                std::vector<std::string> args{};

                // Use getline
                std::stringstream ss{ entire_command.data() };
                while (ss.good()) {
                    std::string arg{};
                    std::getline(ss, arg, ' ');
                    args.push_back(arg);
                }

                if (!args.empty()) {
                    GameThreadWorker::get().enqueue([console_manager, args, this]() {
                        std::scoped_lock _{m_console.autocomplete_mutex};
                        m_console.autocomplete.clear();

                        const auto possible_commands = console_manager->fuzzy_find(utility::widen(args[0]));

                        for (const auto& command : possible_commands) {
                            std::string value = "Command";
                            std::string description = "";

                            try {
                                if (command.value->AsCommand() == nullptr) {
                                    value = std::format("{}", ((sdk::IConsoleVariable*)command.value)->GetFloat());
                                }
                            } catch(...) {
                                value = "Failed to get value.";
                            }

                            try {
                                const auto help_string = command.value->GetHelp();

                                if (help_string != nullptr && !IsBadReadPtr(help_string, sizeof(wchar_t))) {
                                    description = utility::narrow(help_string);
                                }
                            } catch(...) {
                                description = "Failed to get description.";
                            }

                            m_console.autocomplete.emplace_back(AutoComplete{
                                command.value, 
                                utility::narrow(command.key),
                                value,
                                description
                            });
                        }
                    });
                }

                m_console.last_parsed_buffer = entire_command;
            }
        }

        if (ImGui::InputText("##UEVRConsoleInput", m_console.input_buffer.data(), m_console.input_buffer.size(), ImGuiInputTextFlags_EnterReturnsTrue)) {
            m_console.input_buffer[m_console.input_buffer.size() - 1] = '\0';

            if (m_console.input_buffer[0] != '\0') {
                const auto entire_command = std::string_view{ m_console.input_buffer.data() };

                // Split the command into the arguments via ' ' (space).
                std::vector<std::string> args{};

                // Use getline
                std::stringstream ss{ entire_command.data() };
                while (ss.good()) {
                    std::string arg{};
                    std::getline(ss, arg, ' ');
                    args.push_back(arg);
                }

                // Execute the command.
                if (args.size() >= 2) {
                    auto object = console_manager->find(utility::widen(args[0]));
                    const auto is_command = object != nullptr && object->AsCommand() != nullptr;

                    if (object != nullptr && !is_command) {
                        auto var = (sdk::IConsoleVariable*)object;
                        
                        GameThreadWorker::get().enqueue([var, value = utility::widen(args[1])]() {
                            var->Set(value.c_str());
                        });
                    } else if (object != nullptr && is_command) {
                        auto command = (sdk::IConsoleCommand*)object;

                        std::vector<std::wstring> widened_args{};
                        for (auto i = 1; i < args.size(); ++i) {
                            widened_args.push_back(utility::widen(args[i]));
                        }

                        GameThreadWorker::get().enqueue([command, widened_args]() {
                            command->Execute(widened_args);
                        });
                    } else if (object == nullptr) {
                        // Try UEngine::Exec
                        std::string entire_command_str{entire_command.data()};
                        GameThreadWorker::get().enqueue([entire_command_str]() {
                            auto engine = sdk::UGameEngine::get();
                            if (engine != nullptr) {
                                engine->exec(utility::widen(entire_command_str).data());
                            }
                        });
                    }
                }

                m_console.history.push_back(m_console.input_buffer.data());
                m_console.history_index = m_console.history.size();

                m_console.input_buffer.fill('\0');
            }
        }

        // Display autocomplete
        if (!m_console.autocomplete.empty()) {
            // Create a table of all the possible commands.
            if (ImGui::BeginTable("##UEVRAutocomplete", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable)) {
                ImGui::TableSetupColumn("Command", ImGuiTableColumnFlags_WidthFixed, 300.0f);
                ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthFixed, 100.0f);
                ImGui::TableSetupColumn("Description", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableHeadersRow();

                for (const auto& command : m_console.autocomplete) {
                    ImGui::TableNextRow();

                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextUnformatted(command.name.c_str());

                    if (ImGui::IsItemClicked()) {
                        // Copy the command to the input buffer.
                        std::copy(command.name.begin(), command.name.end(), m_console.input_buffer.begin());
                        m_console.input_buffer[command.name.size()] = '\0';
                    }

                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextUnformatted(command.current_value.c_str());

                    ImGui::TableSetColumnIndex(2);
                    ImGui::TextWrapped(command.description.c_str());
                }

                ImGui::EndTable();
            }
        }

        ImGui::End();
    }
}

std::string CVarManager::CVar::get_key_name() {
    ZoneScopedN(__FUNCTION__);

    return std::format("{}_{}", utility::narrow(m_module), utility::narrow(m_name));
}

void CVarManager::CVar::load_internal(const std::string& filename, bool set_defaults) try {
    ZoneScopedN(__FUNCTION__);

    spdlog::info("[CVarManager] Loading {}...", filename);

    const auto cvars_txt = Framework::get_persistent_dir(filename);

    if (!std::filesystem::exists(cvars_txt)) {
        return;
    }

    const auto cfg = wuwa_settings_file::open<utility::Config>(cvars_txt, wuwa_settings_file::Backup::ignore, 1); // read once per CVar: no waiting
    auto value = cfg.get(get_key_name());

    if (!value) {
        // No need to freeze.
        return;
    }
    
    switch (m_type) {
    case Type::BOOL:
    case Type::INT:
        try {
            m_frozen_int_value = *cfg.get<int>(get_key_name());
        } catch(...) {
            m_frozen_int_value = (int)*cfg.get<float>(get_key_name());
        }
        break;
    case Type::FLOAT:
        try {
            m_frozen_float_value = *cfg.get<float>(get_key_name());
        } catch(...) {
            m_frozen_float_value = (float)*cfg.get<int>(get_key_name());
        }
        break;
    }

    m_frozen = true;
} catch(const std::exception& e) {
    spdlog::error("Failed to load {}: {}", filename, e.what());
}

void CVarManager::CVar::save_internal(const std::string& filename) try {
    ZoneScopedN(__FUNCTION__);
    
    spdlog::info("[CVarManager] Saving {}...", filename);

    const auto cvars_txt = Framework::get_persistent_dir(filename);

    utility::Config cfg{};

    switch (m_type) {
    case Type::BOOL:
    case Type::INT:
        cfg.set<int>(get_key_name(), m_frozen_int_value);
        break;
    case Type::FLOAT:
        cfg.set<float>(get_key_name(), m_frozen_float_value);
        break;
    };

    // Called once per slider step from the menu's drawing code: never write the file here.
    wuwa_settings_file::save_later(cvars_txt, cfg.get_key_values(), wuwa_settings_file::Backup::ignore, {}, [filename](bool saved) {
        if (!saved) spdlog::error("[CVarManager] {} not saved: the old file is unchanged", filename);
    });
    m_frozen = true;
} catch (const std::exception& e) {
    spdlog::error("Failed to save {}: {}", filename, e.what());
}

void CVarManager::CVarStandard::load(bool set_defaults) {
    ZoneScopedN(__FUNCTION__);

    load_internal(cvars_standard_txt_name.data(), set_defaults);
}

void CVarManager::CVarStandard::save() {
    ZoneScopedN(__FUNCTION__);

    if (m_cvar == nullptr || *m_cvar == nullptr) {
        // CVar not found, don't save.
        return;
    }

    auto cvar = *m_cvar;

    switch (m_type) {
    case Type::BOOL:
        m_frozen_int_value = cvar->GetInt();
        break;
    case Type::INT:
        m_frozen_int_value = cvar->GetInt();
        break;
    case Type::FLOAT:
        m_frozen_float_value = cvar->GetFloat();
        break;
    default:
        break;
    }

    save_internal(cvars_standard_txt_name.data());
}

void CVarManager::CVarStandard::freeze() {
    ZoneScopedN(__FUNCTION__);

    if (!m_frozen) {
        return;
    }

    if (m_cvar == nullptr || *m_cvar == nullptr) {
        return;
    }

    if (!m_ever_frozen) {
        m_ever_frozen = true;
        SPDLOG_INFO("[CVarManager] (Standard) First time freezing \"{}\"...", utility::narrow(m_name));
    }

    switch(m_type) {
    case Type::BOOL:
        // Limiting the amount of times Set gets called with string conversions.
        if ((*m_cvar)->GetInt() != m_frozen_int_value) {
            (*m_cvar)->Set(std::to_wstring(m_frozen_int_value).c_str());
        }
        break;
    case Type::INT:
        if ((*m_cvar)->GetInt() != m_frozen_int_value) {
            (*m_cvar)->Set(std::to_wstring(m_frozen_int_value).c_str());
        }
        break;
    case Type::FLOAT:
        if ((*m_cvar)->GetFloat() != m_frozen_float_value) {
            (*m_cvar)->Set(std::to_wstring(m_frozen_float_value).c_str());
        }
        break;
    default:
        break;
    };
}

void CVarManager::CVarStandard::update() {
    ZoneScopedN(__FUNCTION__);

    if (m_cvar == nullptr) {
        m_cvar = sdk::find_cvar_cached(m_module, m_name);
    }
}

void CVarManager::CVarStandard::draw_ui() try {
    ZoneScopedN(__FUNCTION__);

    if (m_cvar == nullptr || *m_cvar == nullptr) {
        ImGui::TextWrapped("Failed to find cvar: %s", utility::narrow(m_name).c_str());
        return;
    }

    auto cvar = *m_cvar;
    const auto narrow_name = utility::narrow(m_name);
    
    switch (m_type) {
    case Type::BOOL: {
        auto value = (bool)cvar->GetInt();

        if (ImGui::Checkbox(narrow_name.c_str(), &value)) {
            GameThreadWorker::get().enqueue([sft = shared_from_this(), cvar, value]() {
                try {
                    cvar->Set(std::to_wstring(value).c_str());
                    sft->save();
                } catch (...) {
                    spdlog::error("Failed to set cvar: {}", utility::narrow(sft->get_name()));
                }
            });
        }
        break;
    }
    case Type::INT: {
        auto value = cvar->GetInt();

        if (ImGui::SliderInt(narrow_name.c_str(), &value, m_min_int_value, m_max_int_value)) {
            GameThreadWorker::get().enqueue([sft = shared_from_this(), cvar, value]() {
                try {
                    cvar->Set(std::to_wstring(value).c_str());
                    sft->save();
                } catch(...) {
                    spdlog::error("Failed to set cvar: {}", utility::narrow(sft->get_name()));
                }
            });
        }
        break;
    }
    case Type::FLOAT: {
        auto value = cvar->GetFloat();

        if (ImGui::SliderFloat(narrow_name.c_str(), &value, m_min_float_value, m_max_float_value)) {
            GameThreadWorker::get().enqueue([sft = shared_from_this(), cvar, value]() {
                try {
                    cvar->Set(std::to_wstring(value).c_str());
                    sft->save();
                } catch(...) {
                    spdlog::error("Failed to set cvar: {}", utility::narrow(sft->get_name()));
                }
            });
        }
        break;
    }
    default:
        ImGui::TextWrapped("Unimplemented cvar type: %s", utility::narrow(m_name).c_str());
        break;
    };
} catch(...) {
    ImGui::TextWrapped("Failed to read cvar: %s", utility::narrow(m_name).c_str());
}

void CVarManager::CVarData::load(bool set_defaults) {
    ZoneScopedN(__FUNCTION__);

    load_internal(cvars_data_txt_name.data(), set_defaults);
}

void CVarManager::CVarData::save() {
    ZoneScopedN(__FUNCTION__);

    if (!m_cvar_data) {
        return;
    }

    // Points to the same thing, just different data internally.
    auto cvar_int = m_cvar_data->get<int>();
    auto cvar_float = m_cvar_data->get<float>();

    if (cvar_int == nullptr) {
        return;
    }

    switch (m_type) {
    case Type::BOOL:
        m_frozen_int_value = cvar_int->get();
        break;
    case Type::INT:
        m_frozen_int_value = cvar_int->get();
        break;
    case Type::FLOAT:
        m_frozen_float_value = cvar_float->get();
        break;
    default:
        break;
    };

    save_internal(cvars_data_txt_name.data());
}

void CVarManager::CVarData::freeze() {
    ZoneScopedN(__FUNCTION__);

    if (!m_frozen) {
        return;
    }

    if (!m_cvar_data) {
        return;
    }

    if (!m_ever_frozen) {
        m_ever_frozen = true;
        SPDLOG_INFO("[CVarManager] (Data) First time freezing \"{}\"...", utility::narrow(m_name));
    }

    // Points to the same thing, just different data internally.
    auto cvar_int = m_cvar_data->get<int>();
    auto cvar_float = m_cvar_data->get<float>();

    if (cvar_int == nullptr) {
        return;
    }

    switch (m_type) {
    case Type::BOOL:
        cvar_int->set(m_frozen_int_value);
        break;
    case Type::INT:
        cvar_int->set(m_frozen_int_value);
        break;
    case Type::FLOAT:
        cvar_float->set(m_frozen_float_value);
        break;
    default:
        break;
    };
}

void CVarManager::CVarData::update() {
    ZoneScopedN(__FUNCTION__);

    if (!m_cvar_data) {
        m_cvar_data = sdk::find_cvar_data_cached(m_module, m_name);
    }
}

void CVarManager::CVarData::draw_ui() try {
    ZoneScopedN(__FUNCTION__);

    if (!m_cvar_data) {
        ImGui::TextWrapped("Failed to find cvar data: %s", utility::narrow(m_name).c_str());
        return;
    }

    // Points to the same thing, just different data internally.
    auto cvar_int = m_cvar_data->get<int>();
    auto cvar_float = m_cvar_data->get<float>();

    if (cvar_int == nullptr) {
        ImGui::TextWrapped("Failed to read cvar data: %s", utility::narrow(m_name).c_str());
        return;
    }

    const auto narrow_name = utility::narrow(m_name);

    switch (m_type) {
    case Type::BOOL: {
        auto value = (bool)cvar_int->get();

        if (ImGui::Checkbox(narrow_name.c_str(), &value)) {
            cvar_int->set((int)value); // no need to run on game thread, direct access
            this->save();
        }
        break;
    }
    case Type::INT: {
        auto value = cvar_int->get();

        if (ImGui::SliderInt(narrow_name.c_str(), &value, m_min_int_value, m_max_int_value)) {
            cvar_int->set(value); // no need to run on game thread, direct access
            this->save();
        }
        break;
    }
    case Type::FLOAT: {
        auto value = cvar_float->get();

        if (ImGui::SliderFloat(narrow_name.c_str(), &value, m_min_float_value, m_max_float_value)) {
            cvar_float->set(value); // no need to run on game thread, direct access
            this->save();
        }
        break;
    }
    default:
        ImGui::TextWrapped("Unimplemented cvar type: %s", narrow_name.c_str());
        break;
    }
} catch (...) {
    ImGui::TextWrapped("Failed to read cvar data: %s", utility::narrow(m_name).c_str());
}

static inline void trim(std::string &s) {
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), [](unsigned char ch) {
        return !std::isspace(ch);
    }));

    s.erase(std::find_if(s.rbegin(), s.rend(), [](unsigned char ch) {
        return !std::isspace(ch);
    }).base(), s.end());
}

void CVarManager::execute_console_script(sdk::UGameEngine* engine, const std::string& filename) {
    ZoneScopedN(__FUNCTION__);

    if (engine == nullptr) {
        spdlog::error("[execute_console_script] engine is null");
        return;
    }

    spdlog::info("[execute_console_script] Loading {}...", filename);

    const auto cscript_txt = Framework::get_persistent_dir(filename);

    if (!std::filesystem::exists(cscript_txt)) {
        return;
    }

    std::ifstream cscript_file(utility::widen(cscript_txt.string()));

    if (!cscript_file) {
        spdlog::error("[execute_console_script] Failed to open file {}...", filename);
        return;
    }

    for (std::string line{}; getline(cscript_file, line); ) {
        trim(line);

        // handle comments
        if (line.starts_with('#') || line.starts_with(';')) {
            continue;
        }

        if (line.contains('#')) {
            line = line.substr(0, line.find_first_of('#'));
            trim(line);
        }

        if (line.contains(';')) {
            line = line.substr(0, line.find_first_of(';'));
            trim(line);
        }

        if (line.length() == 0) {
            continue;
        }

        spdlog::debug("[execute_console_script] Attempting to execute \"{}\"", line);
        engine->exec(utility::widen(line));
    }

    spdlog::debug("[execute_console_script] done");
}
