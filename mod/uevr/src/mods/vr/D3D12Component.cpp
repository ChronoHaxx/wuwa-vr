#include <d3dcompiler.h>

#include <openvr.h>
#include <utility/String.hpp>
#include <utility/ScopeGuard.hpp>
#include <utility/Logging.hpp>
#include <utility/WuWaLguiProbe.hpp>
#include <utility/WuWaRunMarker.hpp>
#include <utility/WuWaDesktopHud.hpp>

#include "Framework.hpp"
#include "../VR.hpp"
#include "../WindowMode.hpp"
#include "utility/WuWaHandDemoRenderer.hpp"
#include "utility/WuWaScreenEyeOrder.hpp"
#include "utility/WuWaScreenComposite.hpp"

#include <../../directxtk12-src/Inc/ResourceUploadBatch.h>
#include <../../directxtk12-src/Inc/RenderTargetState.h>

#include "shaders/Compiled/alpha_luminance_sprite_ps_SpritePixelShader.inc"
#include "shaders/Compiled/alpha_luminance_sprite_ps_SpriteVertexShader.inc"

#include "d3d12/DirectXTK.hpp"

#include "D3D12Component.hpp"

//#define AFR_DEPTH_TEMP_DISABLED

constexpr auto ENGINE_SRC_DEPTH = D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
constexpr auto ENGINE_SRC_COLOR = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

namespace vrmod {
vr::EVRCompositorError D3D12Component::on_frame(VR* vr) {
    // First: what follows may free descriptor heaps and textures (a new scene or HUD size), and a panel picture kept
    // back by the last frame may still be drawing with them.
    m_openxr.release_held_panels();

    const auto is_2d_screen = vr->is_using_2d_screen();
    const auto is_mono_theatre = vr->is_using_mono_theatre();
    const int presentation_mode = is_mono_theatre ? 2 : is_2d_screen ? 1 : 0;
    // Track presentation separately from texture dimensions: switching stereo
    // screen <-> mono does not resize either one.
    const bool presentation_changed = m_last_presentation_mode != presentation_mode;
    if (m_openxr.retry_ms != 0 && GetTickCount64() >= m_openxr.retry_ms) {
        m_openxr.retry_ms = 0;
        m_force_reset = true;
    }
    if (m_force_reset || m_last_afr_state != vr->is_using_afr() || presentation_changed) {
        if (!setup()) {
            SPDLOG_ERROR_EVERY_N_SEC(1, "[D3D12 VR] Could not set up, trying again next frame");
            m_force_reset = true;
            return vr::VRCompositorError_None;
        }

        if (presentation_changed) {
            m_memory_watch.switched(GetTickCount64());
            // A prior HUD/stereo image is not a valid first mono image. Keep
            // the layer hidden until copy() successfully releases a new image.
            std::scoped_lock lock{m_openxr.mtx};
            m_openxr.forget_panels();
            if (wuwa_test::is_wuwa()) m_curtain.close(GetTickCount64());
            for (const auto index : {runtimes::OpenXR::SwapchainIndex::UI, runtimes::OpenXR::SwapchainIndex::UI_RIGHT}) {
                const auto it = m_openxr.contexts.find(static_cast<uint32_t>(index));
                if (it != m_openxr.contexts.end()) it->second.ever_acquired = false;
            }
        }
        m_last_presentation_mode = presentation_mode;
        m_last_afr_state = vr->is_using_afr();
    }

    watch_memory(vr);

    auto& hook = g_framework->get_d3d12_hook();

    hook->set_next_present_interval(0); // disable vsync for vr
    
    // get device
    auto device = hook->get_device();

    // get command queue
    auto command_queue = hook->get_command_queue();

    // get swapchain
    auto swapchain = hook->get_swap_chain();

    // get back buffer
    ComPtr<ID3D12Resource> backbuffer{};
    ComPtr<ID3D12Resource> real_backbuffer{};
    auto ue4_texture = VR::get()->m_fake_stereo_hook->get_render_target_manager()->get_render_target();

    if (ue4_texture != nullptr) {
        backbuffer = (ID3D12Resource*)ue4_texture->get_native_resource();
    }

    if (FAILED(swapchain->GetBuffer(swapchain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&real_backbuffer)))) {
        spdlog::error("[VR] Failed to get real back buffer.");
        return vr::VRCompositorError_None;
    }

    if (vr->is_extreme_compatibility_mode_enabled()) {
        backbuffer = real_backbuffer;
    }

    if (backbuffer == nullptr) {
        SPDLOG_ERROR_EVERY_N_SEC(1, "[VR] Failed to get back buffer.");
        return vr::VRCompositorError_None;
    }

    const auto ui_should_invert_alpha = vr->get_overlay_component().should_invert_ui_alpha();

    // Update the UI overlay.
    auto runtime = vr->get_runtime();

    const auto is_same_frame = m_last_rendered_frame > 0 && m_last_rendered_frame == vr->m_render_frame_count;
    m_last_rendered_frame = vr->m_render_frame_count;

    const auto is_actually_afr = vr->is_using_afr();
    const auto is_afr = !is_same_frame && vr->is_using_afr();
    const auto is_left_eye_frame = is_afr && vr->m_render_frame_count % 2 == vr->m_left_eye_interval;
    const auto is_right_eye_frame = !is_afr || vr->m_render_frame_count % 2 == vr->m_right_eye_interval;

    // Sometimes this can happen if pipeline execution does not go exactly as planned
    // so we need to resynchronized or begin the frame again.
    if (runtime->ready()) {
        runtime->fix_frame();
    }

    const auto& ffsr = VR::get()->m_fake_stereo_hook;
    const auto ui_target = ffsr->get_render_target_manager()->get_ui_target();

    const auto frame_count = vr->m_render_frame_count;

    if (m_game_tex.texture.Get() == nullptr && backbuffer.Get() == real_backbuffer.Get()) {
        spdlog::info("[VR] Setting up game texture as copy of backbuffer");
        
        ComPtr<ID3D12Resource> backbuffer_copy{};
        D3D12_HEAP_PROPERTIES heap_props{};
        heap_props.Type = D3D12_HEAP_TYPE_DEFAULT;
        heap_props.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
        heap_props.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

        auto desc = backbuffer->GetDesc();
        desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        desc.Flags &= ~D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;

        m_backbuffer_copy.reset();

        ComPtr<ID3D12Resource> backbuffer_copy2{};

        if (FAILED(device->CreateCommittedResource(&heap_props, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&backbuffer_copy2)))) {
            spdlog::error("[VR] Failed to create backbuffer copy.");
            return vr::VRCompositorError_None;
        }

        if (!m_backbuffer_copy.setup(device, backbuffer_copy2.Get(), std::nullopt, std::nullopt, L"Backbuffer Copy")) {
            spdlog::error("[VR] Failed to fully setup backbuffer copy.");
            m_backbuffer_copy.reset();
        }

        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; // UE backbuffer is not VR compatible, so we need to copy it to a new texture with this one.

        if (FAILED(device->CreateCommittedResource(&heap_props, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&backbuffer_copy)))) {
            spdlog::error("[VR] Failed to create backbuffer copy.");
            return vr::VRCompositorError_None;
        }

        if (!m_game_tex.setup(device, backbuffer_copy.Get(), DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM, L"Game Texture")) {
            spdlog::error("[VR] Failed to fully setup game texture.");
            m_game_tex.reset();
        } else {
            for (auto& commands : m_game_tex_commands) {
                commands.setup(L"Game Texture Commands");
            }
        }
    } else if (backbuffer.Get() != real_backbuffer.Get() && m_game_tex.texture.Get() != backbuffer.Get()) {
        spdlog::info("[VR] Setting up game texture as reference to original");
        m_world_was_ready = false; // a new eye source: its first frame is held back like a resumed world

        if (!m_game_tex.setup(device, backbuffer.Get(), DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM, L"Game Texture")) {
            spdlog::error("[VR] Failed to fully setup game texture.");
            m_game_tex.reset();
        }
    }

    FRHITexture2D* diagnostic_scene_capture{};
    if (vr->is_native_stereo_fix_enabled()) {
        const auto scene_capture = ffsr->get_render_target_manager()->get_scene_capture_render_target();
        diagnostic_scene_capture = scene_capture;
        const auto scene_capture_rt = scene_capture != nullptr ? (ID3D12Resource*)scene_capture->get_native_resource() : nullptr;

        if (scene_capture_rt == nullptr) {
            SPDLOG_INFO_EVERY_N_SEC(2, "[WuWaDiag] D3D12 right-eye composite: scene capture resource is null");
        } else {
            const auto scene_capture_desc = scene_capture_rt->GetDesc();
            const auto game_desc = m_game_tex.texture != nullptr ? m_game_tex.texture->GetDesc() : D3D12_RESOURCE_DESC{};

            SPDLOG_INFO_EVERY_N_SEC(
                2,
                "[WuWaDiag] D3D12 right-eye composite: capture={}x{} game={}x{} expected_eye={}x{} capture_resource={}",
                scene_capture_desc.Width,
                scene_capture_desc.Height,
                game_desc.Width,
                game_desc.Height,
                m_backbuffer_size[0] / 2,
                m_backbuffer_size[1],
                static_cast<const void*>(scene_capture_rt)
            );
        }

        if (scene_capture_rt != nullptr && m_scene_capture_tex.texture.Get() != scene_capture_rt) {
            spdlog::info("[VR] Setting up scene capture texture as reference to original");
            m_world_was_ready = false; // the second eye's source is new (world load): hold its first frame

            if (!m_scene_capture_tex.setup(device, scene_capture_rt, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM, L"Scene Capture Texture")) {
                spdlog::error("[VR] Failed to fully setup scene capture texture.");
                m_scene_capture_tex.reset();
            }
        }

        if (scene_capture_rt == nullptr && m_scene_capture_tex.texture.Get() != nullptr) {
            spdlog::info("[VR] Resetting scene capture texture");

            m_scene_capture_tex.reset();
        }
    } else {
        m_scene_capture_tex.reset();
    }

    // We need to render the scene capture texture to the right side of the double wide texture
    auto pre_render = [&](d3d12::CommandContext& commands, ID3D12Resource* render_target) {
        if (render_target == nullptr || !m_game_tex.texture || !m_scene_capture_tex.texture) {
            commands.recording_rejected = true;
            return;
        }
        const auto target_desc = render_target->GetDesc();
        const auto game_desc = m_game_tex.texture->GetDesc();
        const auto capture_desc = m_scene_capture_tex.texture->GetDesc();
        if (target_desc.Width != m_backbuffer_size[0] || target_desc.Height != m_backbuffer_size[1] ||
            game_desc.Width != target_desc.Width || game_desc.Height != target_desc.Height ||
            capture_desc.Width != target_desc.Width / 2 || capture_desc.Height != target_desc.Height) {
            commands.recording_rejected = true;
            SPDLOG_WARNING_EVERY_N_SEC(2, "[VR] Deferring stereo copy until engine and XR extents agree: game={}x{} capture={}x{} XR={}x{}",
                game_desc.Width, game_desc.Height, capture_desc.Width, capture_desc.Height, target_desc.Width, target_desc.Height);
            return;
        }

        // Also the same for right, even though it's not a double wide texture
        D3D12_BOX left_src_box{
            .left = 0,
            .top = 0,
            .front = 0,
            .right = m_backbuffer_size[0] / 2,
            .bottom = m_backbuffer_size[1],
            .back = 1
        };

        // Which half each source lands in. The first pass renders views[0] to the original
        // target and the scene capture holds views[1], so this is only right while views[0]
        // is genuinely the left eye. See m_native_stereo_fix_swap_eyes in VR.hpp.
        const auto swap_eyes = vr->is_native_stereo_fix_swap_eyes_enabled();
        const UINT half_width = m_backbuffer_size[0] / 2;
        const UINT game_dst_x = swap_eyes ? half_width : 0;
        const UINT capture_dst_x = swap_eyes ? 0 : half_width;

        commands.copy_region_stereo(
            m_game_tex.texture.Get(), m_scene_capture_tex.texture.Get(), render_target,
            &left_src_box, &left_src_box,
            game_dst_x, 0, 0, capture_dst_x, 0, 0,
            D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_RENDER_TARGET
        );
    };

    // For copying the real backbuffer if we need to
    if (m_game_tex.texture.Get() != nullptr && backbuffer == real_backbuffer) {
        const auto idx = swapchain->GetCurrentBackBufferIndex() % m_game_tex_commands.size();
        auto& command_ctx = m_game_tex_commands[idx];
        if (command_ctx.cmd_list != nullptr) {
            command_ctx.wait(INFINITE);
            float clear_color[] = { 0.0f, 0.0f, 0.0f, 0.0f };
            command_ctx.clear_rtv(m_game_tex, (float*)&clear_color, D3D12_RESOURCE_STATE_RENDER_TARGET);
            command_ctx.copy(real_backbuffer.Get(), m_backbuffer_copy.texture.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
            //m_game_tex_commands[idx].copy(backbuffer.Get(), m_game_tex.texture.Get(), D3D12_RESOURCE_STATE_PRESENT, ENGINE_SRC_COLOR);
            d3d12::render_srv_to_rtv(
                m_game_batch.get(),
                command_ctx.cmd_list.Get(),
                m_backbuffer_copy,
                m_game_tex,
                D3D12_RESOURCE_STATE_RENDER_TARGET,
                D3D12_RESOURCE_STATE_RENDER_TARGET
            );
            command_ctx.execute();
        }

        backbuffer = m_game_tex.texture;
    }

    if (ui_target != nullptr) {
        if (m_game_ui_tex.texture.Get() != ui_target->get_native_resource()) {
            if (!m_game_ui_tex.setup(device, 
                (ID3D12Resource*)ui_target->get_native_resource(), 
                DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM,
                L"Game UI Texture"))
            {
                spdlog::error("[VR] Failed to fully setup game UI texture.");
                m_game_ui_tex.reset();
            }
        }

        // Recreate UI texture if needed
        if (!vr->is_extreme_compatibility_mode_enabled()) {
            const auto native = (ID3D12Resource*)ui_target->get_native_resource();
            const auto is_same_native = native == m_last_checked_native;
            m_last_checked_native = native;

            if (native != nullptr && !is_same_native) {
                const auto desc = native->GetDesc();

                if (runtime->is_openxr()) {
                    if (auto it = vr->m_openxr->swapchains.find((uint32_t)runtimes::OpenXR::SwapchainIndex::UI);
                        it != vr->m_openxr->swapchains.end()) 
                    {
                        const auto& uisc = it->second;
                        if (desc.Width != uisc.width ||
                            desc.Height != uisc.height)
                        {
                            SPDLOG_INFO_EVERY_N_SEC(1, "[OpenXR] UI size changed, recreating [{}x{}]->[{}x{}]", desc.Width, desc.Height, uisc.width, uisc.height);
                            ffsr->set_should_recreate_textures(true);
                        }
                    }
                } else if (m_game_ui_tex.texture != nullptr) {
                    const auto ui_desc = m_game_ui_tex.texture->GetDesc();

                    if (desc.Width != ui_desc.Width || desc.Height != ui_desc.Height) {
                        SPDLOG_INFO_EVERY_N_SEC(1, "[OpenVR] UI size changed, recreating texture [{}x{}]->[{}x{}]", desc.Width, desc.Height, ui_desc.Width, ui_desc.Height);
                        ffsr->set_should_recreate_textures(true);
                    }
                }
            } else if (native == nullptr) {
                spdlog::error("[VR] Recreating UI texture because native resource is null");
                ffsr->set_should_recreate_textures(true);
            }
        }
    } else {
        m_game_ui_tex.reset(); // Probably fixes non-resident errors.
    }

    const float clear_color[] = { 0.0f, 0.0f, 0.0f, 0.0f };
    // In both screen modes the panel is the game picture: hiding the HUD (L3 + B)
    // leaves the HUD out of it. Before 1.2.2 the stereo screen dropped its panels
    // instead, a fully black view (Lelouche, 13 Oct 2026); mono was already right.
    const bool composite_hud = !is_2d_screen || vr->is_gui_enabled();
    const auto game_source_desc = m_game_tex.texture ? m_game_tex.texture->GetDesc() : D3D12_RESOURCE_DESC{};
    const bool screen_source_ready = m_game_tex.texture.Get() != nullptr && m_game_tex.srv_heap != nullptr &&
        m_2d_screen_tex[0].texture.Get() != nullptr && m_2d_screen_tex[0].rtv_heap != nullptr &&
        game_source_desc.Width == uint64_t(vr->get_hmd_width()) * (vr->is_extreme_compatibility_mode_enabled() ? 1 : 2) &&
        game_source_desc.Height == vr->get_hmd_height() &&
        game_source_desc.Width == m_backbuffer_size[0] && game_source_desc.Height == m_backbuffer_size[1];
    const bool mono_source_ready = screen_source_ready;

    auto draw_2d_view = [&](d3d12::CommandContext& commands, ID3D12Resource* render_target) {
        // Pose-frame identity is not image identity (for example movie/Slate
        // updates), so compose once per present rather than suppressing it.
        if (is_2d_screen && !screen_source_ready) {
            commands.recording_rejected = true;
            return;
        }
        if (ui_should_invert_alpha && m_game_ui_tex.texture.Get() != nullptr && m_game_ui_tex.srv_heap != nullptr) {
            d3d12::render_srv_to_rtv(m_ui_batch_alpha_invert.get(), commands.cmd_list.Get(), m_game_ui_tex, m_game_ui_tex, std::nullopt, ENGINE_SRC_COLOR, ENGINE_SRC_COLOR);
        }

        draw_spectator_view(commands.cmd_list.Get(), is_right_eye_frame);

        if (is_2d_screen && m_game_tex.texture.Get() != nullptr && m_game_tex.srv_heap != nullptr) {
            // The scene-bearing panel must not inherit arbitrary scene alpha.
            // Preserve encoded RGB and the existing UNORM -> sRGB copy path;
            // only the complete 2D composite is opaque, not the separate HUD.
            for (std::size_t i = 0; i != (is_mono_theatre ? 1U : m_2d_screen_tex.size()); ++i) {
                commands.clear_rtv(m_2d_screen_tex[i], wuwa_screen_composite::opaque_black.data(), ENGINE_SRC_COLOR);
            }

            // The primary game pass is complete even when the secondary capture
            // lacks cinematic content. Mono deliberately uses this source for
            // BOTH eyes, irrespective of NSF SwapEyes; it is not an eye reorder.
            d3d12::render_srv_to_rtv(
                m_game_batch.get(),
                commands.cmd_list.Get(),
                m_game_tex,
                m_2d_screen_tex[0],
                RECT{0, 0, (LONG)((float)m_backbuffer_size[0] / 2.0f), (LONG)m_backbuffer_size[1]},
                ENGINE_SRC_COLOR,
                ENGINE_SRC_COLOR
            );

            if (composite_hud && m_game_ui_tex.texture.Get() != nullptr && m_game_ui_tex.srv_heap != nullptr) {
                d3d12::render_srv_to_rtv(
                    m_game_batch.get(),
                    commands.cmd_list.Get(),
                    m_game_ui_tex,
                    m_2d_screen_tex[0],
                    ENGINE_SRC_COLOR,
                    ENGINE_SRC_COLOR
                );
            }

            if (!is_afr && !is_mono_theatre) {
                // Render right side to right screen tex
                if (m_scene_capture_tex.texture.Get() != nullptr) {
                    d3d12::render_srv_to_rtv(
                        m_game_batch.get(),
                        commands.cmd_list.Get(),
                        m_scene_capture_tex,
                        m_2d_screen_tex[1],
                        ENGINE_SRC_COLOR,
                        ENGINE_SRC_COLOR
                    );
                } else {
                    d3d12::render_srv_to_rtv(
                        m_game_batch.get(),
                        commands.cmd_list.Get(),
                        m_game_tex,
                        m_2d_screen_tex[1],
                        RECT{(LONG)((float)m_backbuffer_size[0] / 2.0f), 0, (LONG)((float)m_backbuffer_size[0]), (LONG)m_backbuffer_size[1]},
                        ENGINE_SRC_COLOR,
                        ENGINE_SRC_COLOR
                    );
                }

                // Same rule as the first panel; either one can be the left eye.
                if (composite_hud && m_game_ui_tex.texture.Get() != nullptr && m_game_ui_tex.srv_heap != nullptr) {
                    d3d12::render_srv_to_rtv(
                        m_game_batch.get(),
                        commands.cmd_list.Get(),
                        m_game_ui_tex,
                        m_2d_screen_tex[1],
                        ENGINE_SRC_COLOR,
                        ENGINE_SRC_COLOR
                    );
                }
            }

            // Clear the RT so the entire background is black when submitting to the compositor
            commands.clear_rtv(m_game_tex, (float*)&clear_color, D3D12_RESOURCE_STATE_RENDER_TARGET);

            if (m_scene_capture_tex.texture.Get() != nullptr) {
                commands.clear_rtv(m_scene_capture_tex, (float*)&clear_color, D3D12_RESOURCE_STATE_RENDER_TARGET);
            }
        }
    };

    // Draws the spectator view
    auto clear_rt = [&](d3d12::CommandContext& commands) {
        if (m_game_ui_tex.texture.Get() == nullptr) {
            return;
        }

        const float ui_clear_color[] = { 0.0f, 0.0f, 0.0f, ui_should_invert_alpha ? 1.0f : 0.0f };
        commands.clear_rtv(m_game_ui_tex, (float*)&ui_clear_color, ENGINE_SRC_COLOR);
    };

    if (runtime->is_openvr() && m_openvr.ui_tex.texture.Get() != nullptr) {
        m_openvr.ui_tex.commands.wait(INFINITE);

        draw_2d_view(m_openvr.ui_tex.commands, nullptr);

        if (is_right_eye_frame) {
            if (is_2d_screen) {
                m_openvr.ui_tex.commands.copy(m_2d_screen_tex[0].texture.Get(), m_openvr.ui_tex.texture.Get(), ENGINE_SRC_COLOR);
            } else if (ui_target != nullptr) {
                m_openvr.ui_tex.commands.copy((ID3D12Resource*)ui_target->get_native_resource(), m_openvr.ui_tex.texture.Get(), ENGINE_SRC_COLOR);
            }
        } else if (is_2d_screen) {
            m_openvr.ui_tex.commands.copy(m_2d_screen_tex[0].texture.Get(), m_openvr.ui_tex.texture.Get(), ENGINE_SRC_COLOR);
        }

        clear_rt(m_openvr.ui_tex.commands);
        m_openvr.ui_tex.commands.execute();
        if (is_mono_theatre && mono_source_ready) {
            m_mono_openvr_ready = true;
        }
    } else if (runtime->is_openxr() && runtime->ready() && vr->m_openxr->frame_began) {
        m_openxr.begin_panels(is_2d_screen || is_mono_theatre, is_mono_theatre, is_afr, m_curtain.settling != 0);
        if (is_right_eye_frame) {
            if (is_mono_theatre) {
                // draw_2d_view inverts HUD alpha and clears source textures:
                // call it ONCE, then share the resulting UI layer with both eyes.
                if (mono_source_ready) {
                    m_openxr.copy((uint32_t)runtimes::OpenXR::SwapchainIndex::UI, m_2d_screen_tex[0].texture.Get(), draw_2d_view, clear_rt, ENGINE_SRC_COLOR);
                }
            } else if (is_2d_screen) {
                if (is_afr) {
                    m_openxr.copy((uint32_t)runtimes::OpenXR::SwapchainIndex::UI_RIGHT, m_2d_screen_tex[0].texture.Get(), draw_2d_view, clear_rt, ENGINE_SRC_COLOR);
                } else {
                    const auto sources = wuwa_screen_eye_order::openxr_sources(
                        vr->is_native_stereo_fix_enabled(), vr->is_native_stereo_fix_swap_eyes_enabled(),
                        is_actually_afr, m_scene_capture_tex.texture.Get() != nullptr && m_scene_capture_tex.srv_heap != nullptr);
                    {
                        // This path composes a fresh simultaneous pair. Early
                        // acquire/wait/release failures must not inherit an
                        // earlier successful pair's readiness. AFR is separate.
                        std::scoped_lock lock{m_openxr.mtx};
                        for (const auto index : {runtimes::OpenXR::SwapchainIndex::UI, runtimes::OpenXR::SwapchainIndex::UI_RIGHT}) {
                            const auto it = m_openxr.contexts.find((uint32_t)index);
                            if (it != m_openxr.contexts.end()) it->second.ever_acquired = false;
                        }
                    }
                    m_openxr.copy((uint32_t)runtimes::OpenXR::SwapchainIndex::UI, m_2d_screen_tex[sources[0]].texture.Get(), draw_2d_view, std::nullopt, ENGINE_SRC_COLOR);
                    if (m_openxr.ever_acquired((uint32_t)runtimes::OpenXR::SwapchainIndex::UI)) {
                        m_openxr.copy((uint32_t)runtimes::OpenXR::SwapchainIndex::UI_RIGHT, m_2d_screen_tex[sources[1]].texture.Get(), std::nullopt, clear_rt, ENGINE_SRC_COLOR);
                    } else {
                        // The first copy owns composition of BOTH panels. If
                        // it was rejected, the second panel is from an older
                        // frame/generation and must not be published alone.
                        std::scoped_lock lock{m_openxr.mtx};
                        const auto it = m_openxr.contexts.find((uint32_t)runtimes::OpenXR::SwapchainIndex::UI_RIGHT);
                        if (it != m_openxr.contexts.end()) it->second.ever_acquired = false;
                    }
                }
            } else if (ui_target != nullptr) {
                const auto ui_resource = (ID3D12Resource*)ui_target->get_native_resource();
                // CPU ordering markers only: copy() can return early and queues GPU work.
                wuwa_lgui_probe::mark_ui_copy("before_copy", (uintptr_t)ui_target, (uintptr_t)ui_resource,
                    frame_count, (uintptr_t)ue4_texture, (uintptr_t)diagnostic_scene_capture);
                m_openxr.copy((uint32_t)runtimes::OpenXR::SwapchainIndex::UI, ui_resource, draw_2d_view, clear_rt, ENGINE_SRC_COLOR);
                wuwa_lgui_probe::mark_ui_copy("copy_returned", (uintptr_t)ui_target, (uintptr_t)ui_resource,
                    frame_count, (uintptr_t)ue4_texture, (uintptr_t)diagnostic_scene_capture);
            }

            auto fw_rt = g_framework->get_rendertarget_d3d12();

            if (fw_rt && g_framework->is_drawing_anything()) {
                m_openxr.copy((uint32_t)runtimes::OpenXR::SwapchainIndex::FRAMEWORK_UI, g_framework->get_rendertarget_d3d12().Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            }
        } else if (is_2d_screen && (!is_mono_theatre ||
                (mono_source_ready))) {
            m_openxr.copy((uint32_t)runtimes::OpenXR::SwapchainIndex::UI, m_2d_screen_tex[0].texture.Get(), draw_2d_view, clear_rt, ENGINE_SRC_COLOR);
        } else {
            m_game_ui_tex.commands.wait(INFINITE);
            if (m_game_ui_tex.commands.ready()) {
                draw_2d_view(m_game_ui_tex.commands, nullptr);
                clear_rt(m_game_ui_tex.commands);
                m_game_ui_tex.commands.execute();
            }
        }
    }

    /*else if (m_game_tex.texture.Get() != nullptr) {
        m_game_tex.commands.wait(INFINITE);
        draw_spectator_view(m_game_tex.commands.cmd_list.Get(), is_right_eye_frame);
        m_game_tex.commands.execute();
    }*/

    ComPtr<ID3D12Resource> scene_depth_tex{};

    if (!vr->is_depth_enabled()) {
        wuwa_panel_release::make_depth(false, false, m_openxr.depth_asked);
    }

    if (!is_mono_theatre && vr->is_depth_enabled() && runtime->is_depth_allowed()) {
        auto& rt_pool = vr->get_render_target_pool_hook();
        scene_depth_tex = rt_pool->get_texture<ID3D12Resource>(L"SceneDepthZ");

        if (scene_depth_tex != nullptr) {
            const auto desc = scene_depth_tex->GetDesc();

            if (runtime->is_openxr()) {
                if (vr->m_openxr->needs_depth_resize(desc.Width, desc.Height) || m_openxr.made_depth_with_null_defaults) {
                    spdlog::info("[OpenXR] Depth size changed, recreating swapchains [{}x{}]", desc.Width, desc.Height);
                    m_openxr.create_swapchains(); // recreate swapchains to match the new depth size
                }

                const auto depth_made = m_openxr.depth_made(is_actually_afr);
                if (wuwa_panel_release::make_depth(true, depth_made, m_openxr.depth_asked)) {
                    spdlog::info("[OpenXR] Depth for the runtime was turned on; making its swapchain with the next frame");
                    m_openxr.last_resolution = {}; // on_reset makes them again only when this differs
                    m_force_reset = true;
                }
                if (!depth_made) {
                    scene_depth_tex.Reset(); // nothing to copy it into yet
                }
            }
        }

    #ifdef AFR_DEPTH_TEMP_DISABLED
        if (is_actually_afr) {
            scene_depth_tex.Reset();
        }
    #endif
    }

    // If m_frame_count is even, we're rendering the left eye.
    if (is_left_eye_frame) {
        m_submitted_left_eye = true;

        // OpenXR texture
        if (!is_mono_theatre && runtime->is_openxr() && vr->m_openxr->ready()) {
            D3D12_BOX src_box{};
            src_box.left = 0;
            src_box.top = 0;
            src_box.bottom = m_backbuffer_size[1];
            src_box.front = 0;
            src_box.back = 1;

            if (vr->is_extreme_compatibility_mode_enabled()) {
                src_box.right = m_backbuffer_size[0];
            } else {
                src_box.right = m_backbuffer_size[0] / 2;
            }

            m_openxr.copy((uint32_t)runtimes::OpenXR::SwapchainIndex::AFR_LEFT_EYE, backbuffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, &src_box);

            if (scene_depth_tex != nullptr) {
                m_openxr.copy((uint32_t)runtimes::OpenXR::SwapchainIndex::AFR_DEPTH_LEFT_EYE, scene_depth_tex.Get(), ENGINE_SRC_DEPTH, nullptr);
            }
        }

        // OpenVR texture
        // Copy the back buffer to the left eye texture
        if (runtime->is_openvr()) {
            m_openvr.copy_left(backbuffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, is_mono_theatre);

            auto openvr = vr->get_runtime<runtimes::OpenVR>();
            const auto submit_pose = openvr->get_pose_for_submit();

            vr::D3D12TextureData_t left {
                m_openvr.get_left().texture.Get(),
                command_queue,
                0
            };
            
            vr::VRTextureWithPose_t left_eye{
                (void*)&left, vr::TextureType_DirectX12, vr::ColorSpace_Auto,
                submit_pose
            };
            const auto left_bounds = vr::VRTextureBounds_t{runtime->view_bounds[0][0], runtime->view_bounds[0][2],
                                                           runtime->view_bounds[0][1], runtime->view_bounds[0][3]};
            auto e = vr::VRCompositor()->Submit(vr::Eye_Left, &left_eye, &left_bounds, vr::EVRSubmitFlags::Submit_TextureWithPose);

            if (e != vr::VRCompositorError_None) {
                spdlog::error("[VR] VRCompositor failed to submit left eye: {}", (int)e);
                return e;
            }
        }
    } else {
        utility::ScopeGuard __{[&]() {
            m_submitted_left_eye = false;
        }};

        // OpenXR texture
        // Mono submits only the composed panel. Copying the unused projection
        // target during a resize can mix the old engine and new XR extents.
        if (!is_mono_theatre && runtime->is_openxr() && vr->m_openxr->ready()) {
            if (is_actually_afr && !is_afr && !m_submitted_left_eye) {
                D3D12_BOX src_box{};
                src_box.left = 0;
                src_box.top = 0;
                src_box.bottom = m_backbuffer_size[1];
                src_box.front = 0;
                src_box.back = 1;

                if (vr->is_extreme_compatibility_mode_enabled()) {
                    src_box.right = m_backbuffer_size[0];
                } else {
                    src_box.right = m_backbuffer_size[0] / 2;
                }

                m_openxr.copy((uint32_t)runtimes::OpenXR::SwapchainIndex::AFR_LEFT_EYE, backbuffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, &src_box);

                if (scene_depth_tex != nullptr) {
                    m_openxr.copy((uint32_t)runtimes::OpenXR::SwapchainIndex::AFR_DEPTH_LEFT_EYE, scene_depth_tex.Get(), ENGINE_SRC_DEPTH, nullptr);
                }
            }

            if (is_actually_afr) {
                D3D12_BOX src_box{};

                if (!vr->is_extreme_compatibility_mode_enabled()) {
                    if (!is_afr) {
                        src_box.left = m_backbuffer_size[0] / 2;
                        src_box.right = m_backbuffer_size[0];
                        src_box.top = 0;
                        src_box.bottom = m_backbuffer_size[1];
                        src_box.front = 0;
                        src_box.back = 1;
                    } else { // Copy the left eye on AFR
                        src_box.left = 0;
                        src_box.right = m_backbuffer_size[0] / 2;
                        src_box.top = 0;
                        src_box.bottom = m_backbuffer_size[1];
                        src_box.front = 0;
                        src_box.back = 1;
                    }   
                } else {
                    src_box.left = 0;
                    src_box.right = m_backbuffer_size[0];
                    src_box.top = 0;
                    src_box.bottom = m_backbuffer_size[1];
                    src_box.front = 0;
                    src_box.back = 1;
                }

                m_openxr.copy((uint32_t)runtimes::OpenXR::SwapchainIndex::AFR_RIGHT_EYE, backbuffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, &src_box);

                if (scene_depth_tex != nullptr) {
                    m_openxr.copy((uint32_t)runtimes::OpenXR::SwapchainIndex::AFR_DEPTH_RIGHT_EYE, scene_depth_tex.Get(), ENGINE_SRC_DEPTH, nullptr);
                }
            } else {
                // Copy over the entire double wide instead
                if (m_scene_capture_tex.texture.Get() == nullptr) {
                    m_openxr.copy((uint32_t)runtimes::OpenXR::SwapchainIndex::DOUBLE_WIDE, backbuffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr);
                } else {
                    m_openxr.copy((uint32_t)runtimes::OpenXR::SwapchainIndex::DOUBLE_WIDE, nullptr, pre_render, std::nullopt, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr);
                }

                if (scene_depth_tex != nullptr) {
                    m_openxr.copy((uint32_t)runtimes::OpenXR::SwapchainIndex::DEPTH, scene_depth_tex.Get(), ENGINE_SRC_DEPTH, nullptr);
                }
            }
        }

        // OpenVR texture
        // Copy the back buffer to the left and right eye textures.
        if (runtime->is_openvr()) {
            auto openvr = vr->get_runtime<runtimes::OpenVR>();
            const auto submit_pose = openvr->get_pose_for_submit();

            if (!is_afr) {
                m_openvr.copy_left(backbuffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, is_mono_theatre);

                vr::D3D12TextureData_t left {
                    m_openvr.get_left().texture.Get(),
                    command_queue,
                    0
                };

                vr::VRTextureWithPose_t left_eye{
                    (void*)&left, vr::TextureType_DirectX12, vr::ColorSpace_Auto,
                    submit_pose
                };
                const auto left_bounds = vr::VRTextureBounds_t{runtime->view_bounds[0][0], runtime->view_bounds[0][2],
                                                               runtime->view_bounds[0][1], runtime->view_bounds[0][3]};
                auto e = vr::VRCompositor()->Submit(vr::Eye_Left, &left_eye, &left_bounds, vr::EVRSubmitFlags::Submit_TextureWithPose);

                if (e != vr::VRCompositorError_None) {
                    spdlog::error("[VR] VRCompositor failed to submit left eye: {}", (int)e);
                    //return e; // dont return because it will just completely stop us from even getting to the right eye which could be catastrophic
                }
            }

            if (!is_afr) {
                if (m_scene_capture_tex.texture.Get() == nullptr) {
                    m_openvr.copy_right(backbuffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, is_mono_theatre);
                } else {
                    m_openvr.copy_left_to_right(m_scene_capture_tex.texture.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, is_mono_theatre);
                }
            } else {
                m_openvr.copy_left_to_right(backbuffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, is_mono_theatre);
            }

            vr::D3D12TextureData_t right {
                m_openvr.get_right().texture.Get(),
                command_queue,
                0
            };

            vr::VRTextureWithPose_t right_eye{
                (void*)&right, vr::TextureType_DirectX12, vr::ColorSpace_Auto,
                submit_pose
            };
            const auto right_bounds = vr::VRTextureBounds_t{runtime->view_bounds[1][0], runtime->view_bounds[1][2],
                                                            runtime->view_bounds[1][1], runtime->view_bounds[1][3]};
            auto e = vr::VRCompositor()->Submit(vr::Eye_Right, &right_eye, &right_bounds, vr::EVRSubmitFlags::Submit_TextureWithPose);
            runtime->frame_synced = false;

            if (e != vr::VRCompositorError_None) {
                spdlog::error("[VR] VRCompositor failed to submit right eye: {}", (int)e);
                return e;
            } else {
                vr->m_submitted = true;
            }

            ++m_openvr.texture_counter;
        }
    }

    if (is_right_eye_frame) {
        if ((runtime->ready() && vr->get_synchronize_stage() == VR::SynchronizeStage::VERY_LATE) || !runtime->got_first_sync) {
            //vr->update_hmd_state();
        }
    }

    vr::EVRCompositorError e = vr::EVRCompositorError::VRCompositorError_None;

    if (is_right_eye_frame) {
        ////////////////////////////////////////////////////////////////////////////////
        // OpenXR start ////////////////////////////////////////////////////////////////
        ////////////////////////////////////////////////////////////////////////////////
        if (runtime->is_openxr() && vr->m_openxr->ready()) {
            if (!vr->m_openxr->frame_began) {
                vr->m_openxr->begin_frame();
            }

            thread_local std::vector<XrCompositionLayerBaseHeader*> quad_layers{}; quad_layers.clear();

            auto& openxr_overlay = vr->get_overlay_component().get_openxr();

            if (is_mono_theatre) {
                if (m_openxr.ever_acquired((uint32_t)runtimes::OpenXR::SwapchainIndex::UI)) {
                    const auto scene_layer = openxr_overlay.generate_slate_layer(
                        runtimes::OpenXR::SwapchainIndex::UI, XrEyeVisibility::XR_EYE_VISIBILITY_BOTH);
                    if (scene_layer) {
                        constexpr auto alpha_flags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT |
                            XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
                        scene_layer->get().layerFlags &= ~alpha_flags;
                        quad_layers.push_back(&scene_layer->get());
                    }
                }
            } else if (is_2d_screen) {
                const auto left_layer = openxr_overlay.generate_slate_layer(runtimes::OpenXR::SwapchainIndex::UI, XrEyeVisibility::XR_EYE_VISIBILITY_LEFT);
                const auto right_layer = openxr_overlay.generate_slate_layer(runtimes::OpenXR::SwapchainIndex::UI_RIGHT, XrEyeVisibility::XR_EYE_VISIBILITY_RIGHT);

                // These layers contain the complete game scene, not a floating
                // HUD. Match opaque projection semantics for both quad/cylinder.
                // The ordinary HUD builder restores its alpha flags next frame.
                constexpr auto alpha_flags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT |
                    XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
                const bool screen_pair_ready = left_layer && right_layer &&
                    m_openxr.ever_acquired((uint32_t)runtimes::OpenXR::SwapchainIndex::UI) &&
                    m_openxr.ever_acquired((uint32_t)runtimes::OpenXR::SwapchainIndex::UI_RIGHT);
                if (screen_pair_ready) {
                    left_layer->get().layerFlags &= ~alpha_flags;
                    quad_layers.push_back((XrCompositionLayerBaseHeader*)&left_layer->get());
                    right_layer->get().layerFlags &= ~alpha_flags;
                    quad_layers.push_back((XrCompositionLayerBaseHeader*)&right_layer->get());
                }
            } else if (m_openxr.ever_acquired((uint32_t)runtimes::OpenXR::SwapchainIndex::UI)) {
                const auto slate_layer = openxr_overlay.generate_slate_layer();

                if (slate_layer) {
                    quad_layers.push_back(&slate_layer->get());
                }   
            }
            
            if (m_openxr.ever_acquired((uint32_t)runtimes::OpenXR::SwapchainIndex::FRAMEWORK_UI)) {
                const auto framework_quad = openxr_overlay.generate_framework_ui_quad();
                if (framework_quad) {
                    quad_layers.push_back((XrCompositionLayerBaseHeader*)&framework_quad->get());
                }
                if (const auto beam = openxr_overlay.generate_framework_beam_quad()) {
                    quad_layers.push_back((XrCompositionLayerBaseHeader*)&beam->get());
                }
            }

            // WuWa: at VR start the native stereo fix draws one view until its scene capture exists (about
            // 9 s, FFakeStereoRenderingHook get_desired_number_of_views_hook); the double-wide's right half is
            // unrendered, so the left eye showed the world and the right eye black. Hold the world in both
            // eyes until the pair can exist, at most 20 s in case the capture never comes.
            const bool capture_missing = !is_actually_afr && vr->is_native_stereo_fix_enabled() &&
                m_scene_capture_tex.texture.Get() == nullptr;
            const auto pair_now = GetTickCount64();
            if (capture_missing && m_pair_pending_since == 0) {
                m_pair_pending_since = pair_now;
                m_pair_pending_frames = 0;
                spdlog::info("[WuWaFrame] world held: the second eye has no scene capture yet");
            }
            const bool pair_pending = capture_missing && pair_now - m_pair_pending_since < 20000;
            if (pair_pending) {
                ++m_pair_pending_frames;
            } else if (m_pair_pending_since != 0 && !capture_missing) {
                spdlog::info("[WuWaFrame] world released after {} held frames ({} ms)", m_pair_pending_frames,
                    pair_now - m_pair_pending_since);
                m_pair_pending_since = 0;
            } else if (capture_missing && m_pair_pending_frames != 0) {
                spdlog::warn("[WuWaFrame] no scene capture after 20 s; showing the world without its second eye");
                m_pair_pending_frames = 0;
            }
            const bool world_acquired = is_actually_afr ?
                m_openxr.ever_acquired((uint32_t)runtimes::OpenXR::SwapchainIndex::AFR_LEFT_EYE) &&
                m_openxr.ever_acquired((uint32_t)runtimes::OpenXR::SwapchainIndex::AFR_RIGHT_EYE) :
                m_openxr.ever_acquired((uint32_t)runtimes::OpenXR::SwapchainIndex::DOUBLE_WIDE);
            const bool world_ready = !pair_pending && world_acquired;
            // WuWa: after frames without the world (story transitions, view switches) the first
            // copy back showed a black left eye and a stale, offset right eye for one frame (the
            // second eye's capture is recreated black). Show the world from the second ready frame.
            const bool world_resumed = world_ready && m_world_was_ready;
            m_world_was_ready = world_ready && !is_mono_theatre;
            // The panels stay in the frame while the curtain is closed, a millimetre wide, so the runtime has their new
            // pictures by the time it opens.
            const auto acquired = [&](runtimes::OpenXR::SwapchainIndex index) { return m_openxr.ever_acquired((uint32_t)index); };
            const bool view_ready = is_mono_theatre ? acquired(runtimes::OpenXR::SwapchainIndex::UI) :
                is_2d_screen ? acquired(runtimes::OpenXR::SwapchainIndex::UI) && acquired(runtimes::OpenXR::SwapchainIndex::UI_RIGHT) :
                world_resumed;
            const bool curtain = m_curtain.hides(view_ready, pair_now);
            thread_local std::vector<std::pair<XrCompositionLayerQuad*, XrExtent2Df>> covered{}; covered.clear();
            if (curtain) {
                std::erase_if(quad_layers, [](const auto* layer) { return layer->type != XR_TYPE_COMPOSITION_LAYER_QUAD; });
                for (auto* layer : quad_layers) {
                    auto* quad = reinterpret_cast<XrCompositionLayerQuad*>(layer);
                    covered.emplace_back(quad, quad->size);
                    quad->size = {0.001f, 0.001f};
                }
            }
            const bool omit_world = is_mono_theatre || !world_resumed || curtain;
            auto result = vr->m_openxr->end_frame(quad_layers, scene_depth_tex.Get() != nullptr && !omit_world, omit_world);

            if (result == XR_ERROR_LAYER_INVALID) {
                spdlog::info("[VR] Attempting to correct invalid layer");

                m_openxr.wait_for_all_copies();

                spdlog::info("[VR] Calling xrEndFrame again");
                result = vr->m_openxr->end_frame(quad_layers, false, omit_world);
            }
            // Other panels take their size from these (the menu from the HUD's).
            for (const auto& [quad, size] : covered) quad->size = size;

            vr->m_openxr->needs_pose_update = true;
            vr->m_submitted = result == XR_SUCCESS;
        }

        ////////////////////////////////////////////////////////////////////////////////
        // OpenVR start ////////////////////////////////////////////////////////////////
        ////////////////////////////////////////////////////////////////////////////////
        if (runtime->is_openvr()) {
            if (runtime->needs_pose_update) {
                vr->m_submitted = false;
                spdlog::info("[VR] Runtime needed pose update inside present (frame {})", vr->m_frame_count);
                return vr::VRCompositorError_None;
            }

            //++m_openvr.texture_counter;
        }

        // Allows the desktop window to be recorded.
        /*if (vr->m_desktop_fix->value()) {
            if (runtime->ready() && m_prev_backbuffer != backbuffer && m_prev_backbuffer != nullptr) {
                m_generic_commands[frame_count % 3].wait(INFINITE);
                m_generic_commands[frame_count % 3].copy(m_prev_backbuffer.Get(), backbuffer.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_PRESENT);
                m_generic_commands[frame_count % 3].execute();
            }
        }*/
    }

    m_prev_backbuffer = backbuffer;

    return e;
}

std::unique_ptr<DirectX::DX12::SpriteBatch> D3D12Component::setup_sprite_batch_pso(
    DXGI_FORMAT output_format, 
    std::span<const uint8_t> ps, 
    std::span<const uint8_t> vs, 
    std::optional<DirectX::SpriteBatchPipelineStateDescription> pd) 
{
    spdlog::info("[D3D12] Setting up sprite batch PSO");

    auto& hook = g_framework->get_d3d12_hook();

    auto device = hook->get_device();
    auto command_queue = hook->get_command_queue();
    auto swapchain = hook->get_swap_chain();

    DirectX::ResourceUploadBatch upload{ device };
    upload.Begin();

    if (!pd) {
        pd = DirectX::SpriteBatchPipelineStateDescription{DirectX::RenderTargetState{output_format, DXGI_FORMAT_UNKNOWN}};
    }

    if (ps.size() > 0) {
        pd->customPixelShader = D3D12_SHADER_BYTECODE{ps.data(), ps.size()};
    }

    if (vs.size() > 0) {
        pd->customVertexShader = D3D12_SHADER_BYTECODE{vs.data(), vs.size()};
    }

    auto batch = std::make_unique<DirectX::DX12::SpriteBatch>(device, upload, *pd);

    auto result = upload.End(command_queue);
    result.wait();

    spdlog::info("[D3D12] Sprite batch PSO setup complete");

    return batch;
}

void D3D12Component::watch_memory(VR* vr) {
    const auto now = GetTickCount64();
    if (!m_memory_watch.due(now)) {
        return;
    }

    if (m_memory_adapter == nullptr && !m_memory_adapter_tried) {
        m_memory_adapter_tried = true;
        auto& hook = g_framework->get_d3d12_hook();
        ComPtr<IDXGIFactory4> factory{};
        if (hook->get_device() == nullptr || hook->get_swap_chain() == nullptr ||
            FAILED(hook->get_swap_chain()->GetParent(IID_PPV_ARGS(&factory))) ||
            FAILED(factory->EnumAdapterByLuid(hook->get_device()->GetAdapterLuid(), IID_PPV_ARGS(&m_memory_adapter)))) {
            spdlog::info("[WuWaMemory] this graphics card's memory cannot be read");
        }
    }

    wuwa_memory_watch::Reading reading{};
    DXGI_QUERY_VIDEO_MEMORY_INFO card{}, pc{};
    if (m_memory_adapter != nullptr &&
        SUCCEEDED(m_memory_adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &card)) &&
        SUCCEEDED(m_memory_adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &pc))) {
        reading = {card.CurrentUsage, card.Budget, pc.CurrentUsage};
    }

    const auto say = m_memory_watch.judge(now, reading);
    if (say == wuwa_memory_watch::Say::nothing || reading.budget == 0) {
        return;
    }

    constexpr uint64_t mb = 1024 * 1024;
    const auto line = fmt::format("[WuWaMemory] {}: view {}, eye {}x{}, graphics card {} of {} MB, PC memory {} MB",
        say == wuwa_memory_watch::Say::full ? "the graphics card is full, expect a much lower frame rate" : "5 s after a view switch",
        m_last_presentation_mode, vr->get_hmd_width(), vr->get_hmd_height(), reading.used / mb, reading.budget / mb, reading.shared / mb);
    if (say == wuwa_memory_watch::Say::full) {
        spdlog::warn("{}", line);
    } else {
        spdlog::info("{}", line);
    }
}

void D3D12Component::draw_spectator_view(ID3D12GraphicsCommandList* command_list, bool is_right_eye_frame) {
    if (command_list == nullptr || m_game_ui_tex.texture == nullptr) {
        return;
    }

    if (m_game_ui_tex.srv_heap == nullptr || m_game_ui_tex.srv_heap->Heap() == nullptr) {
        return;
    }

    if (m_game_tex.texture == nullptr || m_game_tex.srv_heap == nullptr || m_game_tex.srv_heap->Heap() == nullptr) {
        return;
    }

    const auto& vr = VR::get();

    if (!vr->is_hmd_active() || !vr->m_desktop_fix->value()) {
        return;
    }

    auto& hook = g_framework->get_d3d12_hook();

    auto device = hook->get_device();
    auto command_queue = hook->get_command_queue();
    auto swapchain = hook->get_swap_chain();

    ComPtr<ID3D12Resource> backbuffer{};
    const auto index = swapchain->GetCurrentBackBufferIndex();

    if (FAILED(swapchain->GetBuffer(index, IID_PPV_ARGS(&backbuffer)))) {
        return;
    }

    if (index >= m_backbuffer_textures.size()) {
        m_backbuffer_textures.resize(index + 1);
        spdlog::info("[VR] Resized backbuffer textures to {}", index + 1);

        for (auto& tex : m_backbuffer_textures) {
            if (tex == nullptr) {
                tex = std::make_unique<d3d12::TextureContext>();
            }
        }
    }

    auto& backbuffer_ctx_ptr = m_backbuffer_textures[index];
    
    if (backbuffer_ctx_ptr == nullptr) {
        // if this has happened, assume the rest of the textures are also null
        for (auto& tex : m_backbuffer_textures) {
            if (tex == nullptr) {
                tex = std::make_unique<d3d12::TextureContext>();
            }
        }
    }

    auto& backbuffer_ctx = *backbuffer_ctx_ptr;

    const auto desc = backbuffer->GetDesc();

    if (backbuffer_ctx.texture.Get() != backbuffer.Get()) {
        if (!backbuffer_ctx.setup(device, backbuffer.Get(), std::nullopt, std::nullopt, L"Backbuffer")) {
            spdlog::error("[VR] Failed to setup backbuffer RTV (D3D12)");
            return;
        }

        spdlog::info("[VR] Created backbuffer RTV (D3D12)");
    }

    if (backbuffer_ctx.rtv_heap == nullptr || backbuffer_ctx.rtv_heap->Heap() == nullptr) {
        spdlog::error("[VR] Backbuffer RTV heap is null (D3D12)");
        return;
    }

    // Copy the previous right eye frame to the left eye frame
    const auto prev_index = (index + m_backbuffer_textures.size() - 1) % m_backbuffer_textures.size();
    if (vr->is_using_afr() && !is_right_eye_frame && m_backbuffer_textures[prev_index]->texture != nullptr) {
        const auto& last_right_eye_buffer = m_backbuffer_textures[prev_index]->texture;

        if (backbuffer.Get() != last_right_eye_buffer.Get()) {
            m_generic_commands[index % 3].wait(INFINITE);
            m_generic_commands[index % 3].copy(last_right_eye_buffer.Get(), backbuffer.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_PRESENT);
            m_generic_commands[index % 3].execute();

            return;
        }
    }

    auto& batch = m_backbuffer_batch;

    D3D12_VIEWPORT viewport{};
    viewport.Width = (float)desc.Width;
    viewport.Height = (float)desc.Height;
    viewport.MaxDepth = 1.0f;
    
    batch->SetViewport(viewport);

    D3D12_RECT scissor_rect{};
    scissor_rect.left = 0;
    scissor_rect.top = 0;
    scissor_rect.right = (LONG)desc.Width;
    scissor_rect.bottom = (LONG)desc.Height;

    // Transition backbuffer to D3D12_RESOURCE_STATE_RENDER_TARGET
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = backbuffer.Get();
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    command_list->ResourceBarrier(1, &barrier);

    // Set RTV to backbuffer
    D3D12_CPU_DESCRIPTOR_HANDLE rtv_heaps[] = { backbuffer_ctx.get_rtv() };
    command_list->OMSetRenderTargets(1, rtv_heaps, FALSE, nullptr);

    // Clear backbuffer
    const float bb_clear_color[] = { 0.0f, 0.0f, 0.0f, 0.0f };
    command_list->ClearRenderTargetView(backbuffer_ctx.get_rtv(), bb_clear_color, 0, nullptr);

    // Setup viewport and scissor rects
    command_list->RSSetViewports(1, &viewport);
    command_list->RSSetScissorRects(1, &scissor_rect);

    batch->Begin(command_list, DirectX::DX12::SpriteSortMode::SpriteSortMode_Immediate);

    RECT dest_rect{ 0, 0, (LONG)desc.Width, (LONG)desc.Height };

    const auto aspect_ratio = (float)desc.Width / (float)desc.Height;

    const auto eye_width = ((float)m_backbuffer_size[0] / 2.0f);
    const auto eye_height = (float)m_backbuffer_size[1];
    const auto eye_aspect_ratio = eye_width / eye_height;

    const auto original_centerw = (float)eye_width / 2.0f;
    const auto original_centerh = (float)eye_height / 2.0f;

    ///////////////
    // Eye (game) texture
    ///////////////
    // only show one half of the double wide texture (right side)
    RECT source_rect{};

    // Show left side when using AFR or native stereo fix
    if (vr->is_using_afr() || vr->is_native_stereo_fix_enabled()) {
        source_rect.left = 0;
        source_rect.top = 0;
        source_rect.right = m_backbuffer_size[0] / 2;
        source_rect.bottom = m_backbuffer_size[1];
    } else {
        source_rect.left = (LONG)m_backbuffer_size[0] / 2;
        source_rect.top = 0;
        source_rect.right = m_backbuffer_size[0];
        source_rect.bottom = m_backbuffer_size[1];
    }

    // Correct left/top/right/bottom to match the aspect ratio of the game
    if (eye_aspect_ratio > aspect_ratio) {
        const auto new_width = eye_height * aspect_ratio;
        const auto new_centerw = new_width / 2.0f;
        source_rect.left = (LONG)(original_centerw - new_centerw);
        source_rect.right = (LONG)(original_centerw + new_centerw);
    } else {
        const auto new_height = eye_width / aspect_ratio;
        const auto new_centerh = new_height / 2.0f;
        source_rect.top = (LONG)(original_centerh - new_centerh);
        source_rect.bottom = (LONG)(original_centerh + new_centerh);
    }

    // Set descriptor heaps
    ID3D12DescriptorHeap* game_heaps[] = { m_game_tex.srv_heap->Heap() };
    command_list->SetDescriptorHeaps(1, game_heaps);

    // Where a point of the shown eye (0..1 of its texture) lands in the window, the same mapping as the eye
    // image below, for the HUD "as in the headset" (utility/WuWaDesktopHud.hpp).
    struct EyeToWindow {
        bool steady{};
        float scale{}, turn{};
        glm::vec2 eye{}, origin{}, centre{}, offset{}, stretch{};
        glm::vec2 operator()(glm::vec2 uv) const {
            if (!steady) return (uv * eye - offset) * stretch;
            const glm::vec2 p = (uv * eye - origin) * scale;
            return centre + glm::vec2{p.x * std::cos(turn) - p.y * std::sin(turn), p.x * std::sin(turn) + p.y * std::cos(turn)};
        }
    } to_window{};
    to_window.eye = {eye_width, eye_height};

    const auto& wuwa = vr->get_wuwa_controls();
    if (wuwa.steady_desktop_view() && !wuwa_steady_view::bypassed() && eye_aspect_ratio <= aspect_ratio) {
        // WuWa: steady desktop view (utility/WuWaSteadyView.hpp). A slightly narrower crop leaves
        // a margin; the crop follows the smoothed head pose this frame was rendered with.
        constexpr float margin = 0.07f; // of the eye width, each side
        const auto crop_width = eye_width * (1.0f - 2.0f * margin);
        Vector4f tangents{};
        {
            const auto runtime = vr->get_runtime();
            std::shared_lock _{ runtime->projections_mtx };
            tangents = runtime->raw_projections[0];
        }
        const auto across = std::abs(tangents[0]) + std::abs(tangents[1]);
        const auto down = std::abs(tangents[2]) + std::abs(tangents[3]);
        const auto fx = across > 0.01f ? eye_width / across : eye_width / 2.0f;
        const auto fy = down > 0.01f ? eye_height / down : fx;
        const auto rotation = glm::quat_cast(vr->get_hmd_rotation(static_cast<uint32_t>(vr->m_render_frame_count)));
        const auto now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const auto max_angle = std::atan(eye_width * margin / fx);
        const auto crop = m_steady_view.update(rotation, now, wuwa.steady_desktop_seconds(), max_angle, fx, fy);
        const auto margin_y = (eye_height - crop_width / aspect_ratio) / 2.0f;
        ++wuwa_steady_view::frames_steadied;
        wuwa_steady_view::last_dx = crop.dx; wuwa_steady_view::last_dy = crop.dy; wuwa_steady_view::last_roll = crop.roll;
        const RECT eye_rect{ (LONG)source_rect.left, 0, (LONG)(source_rect.left + eye_width), (LONG)eye_height };
        const DirectX::XMFLOAT2 origin{
            original_centerw + std::clamp(crop.dx, -eye_width * margin, eye_width * margin),
            original_centerh + std::clamp(crop.dy, -margin_y, margin_y) };
        to_window.steady = true;
        to_window.scale = (float)desc.Width / crop_width;
        to_window.turn = -crop.roll;
        to_window.origin = {origin.x, origin.y};
        to_window.centre = {(float)desc.Width / 2.0f, (float)desc.Height / 2.0f};
        batch->Draw(m_game_tex.get_srv_gpu(),
            DirectX::XMUINT2{ (uint32_t)m_backbuffer_size[0], (uint32_t)m_backbuffer_size[1] },
            DirectX::XMFLOAT2{ (float)desc.Width / 2.0f, (float)desc.Height / 2.0f },
            &eye_rect, DirectX::Colors::White, -crop.roll, origin, (float)desc.Width / crop_width);
    } else {
        m_steady_view.reset();
        to_window.offset = {(float)source_rect.left, (float)source_rect.top};
        to_window.stretch = {(float)desc.Width / (float)(std::max)(1L, source_rect.right - source_rect.left),
                             (float)desc.Height / (float)(std::max)(1L, source_rect.bottom - source_rect.top)};
        batch->Draw(m_game_tex.get_srv_gpu(), 
            DirectX::XMUINT2{ (uint32_t)m_backbuffer_size[0], (uint32_t)m_backbuffer_size[1] },
            dest_rect,
            &source_rect, 
            DirectX::Colors::White);
    }

    //////
    // UI
    //////
    // Set descriptor heaps
    ID3D12DescriptorHeap* ui_heaps[] = { m_game_ui_tex.srv_heap->Heap() };
    command_list->SetDescriptorHeaps(1, ui_heaps);

    // WuWa: in full VR the HUD can sit where the headset shows it: the overlay's HUD panel projected into
    // the shown (left) eye. Otherwise, and whenever that cannot be worked out, it fills the window as before.
    bool hud_placed = false;
    const auto runtime = vr->get_runtime();
    if (wuwa.desktop_hud_as_headset() && vr->is_native_stereo_fix_enabled() && !vr->is_using_afr() &&
        !vr->is_using_2d_screen() && runtime->is_openxr()) {
        if (const auto panel = wuwa_desktop_hud::latest(GetTickCount64())) {
            wuwa_desktop_hud::EyeImage eye{};
            {
                std::shared_lock _{ runtime->projections_mtx };
                for (int i = 0; i < 4; ++i) {
                    eye.tangents[i] = runtime->raw_projections[0][i];
                    eye.bounds[i] = runtime->view_bounds[0][i];
                }
            }
            const auto frame = static_cast<uint32_t>(vr->m_render_frame_count);
            const auto eye_tracking = vr->get_hmd_transform(frame) * vr->get_eye_transform(0);
            if (const auto corners = wuwa_desktop_hud::project(*panel, eye_tracking, eye)) {
                if (const auto at = wuwa_desktop_hud::place(*corners, to_window)) {
                    const float w = (float)desc.Width, h = (float)desc.Height;
                    batch->Draw(m_game_ui_tex.get_srv_gpu(), DirectX::XMUINT2{ (uint32_t)desc.Width, (uint32_t)desc.Height },
                        DirectX::XMFLOAT2{ at->centre.x, at->centre.y }, nullptr, DirectX::Colors::White, at->rotation,
                        DirectX::XMFLOAT2{ w / 2.0f, h / 2.0f }, DirectX::XMFLOAT2{ at->size.x / w, at->size.y / h });
                    hud_placed = true;
                }
            }
        }
    }
    if (!hud_placed) {
        batch->Draw(m_game_ui_tex.get_srv_gpu(), 
            DirectX::XMUINT2{ (uint32_t)desc.Width, (uint32_t)desc.Height },
            dest_rect, 
            DirectX::Colors::White);
    }

    batch->End();

    // WuWa: Start/End run sync square (desktop view only), see utility/WuWaRunMarker.hpp.
    if (wuwa_run::take_flash()) {
        const float magenta[]{ 1.0f, 0.0f, 1.0f, 1.0f };
        const auto size = (LONG)(desc.Height / 10);
        const D3D12_RECT square{ 0, 0, size, size };
        command_list->ClearRenderTargetView(backbuffer_ctx.get_rtv(), magenta, 1, &square);
    }

    // Transition backbuffer to D3D12_RESOURCE_STATE_PRESENT
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    command_list->ResourceBarrier(1, &barrier);
}

void D3D12Component::clear_backbuffer() {
    auto& hook = g_framework->get_d3d12_hook();
    auto device = hook->get_device();
    auto swapchain = hook->get_swap_chain();

    if (device == nullptr || swapchain == nullptr) {
        return;
    }

    ComPtr<ID3D12Resource> backbuffer{};
    const auto index = swapchain->GetCurrentBackBufferIndex();

    if (FAILED(swapchain->GetBuffer(index, IID_PPV_ARGS(&backbuffer)))) {
        return;
    }

    if (backbuffer == nullptr) {
        return;
    }

    if (index >= m_backbuffer_textures.size()) {
        m_backbuffer_textures.resize(index + 1);
        spdlog::info("[VR] Resized backbuffer textures to {}", index + 1);

        for (auto& tex : m_backbuffer_textures) {
            if (tex == nullptr) {
                tex = std::make_unique<d3d12::TextureContext>();
            }
        }
    }

    auto& backbuffer_ctx_ptr = m_backbuffer_textures[index];
    
    if (backbuffer_ctx_ptr == nullptr) {
        // if this has happened, assume the rest of the textures are also null
        for (auto& tex : m_backbuffer_textures) {
            if (tex == nullptr) {
                tex = std::make_unique<d3d12::TextureContext>();
            }
        }
    }

    auto& backbuffer_ctx = *backbuffer_ctx_ptr;

    if (backbuffer_ctx.texture.Get() != backbuffer.Get()) {
        if (!backbuffer_ctx.setup(device, backbuffer.Get(), std::nullopt, std::nullopt, L"Backbuffer")) {
            spdlog::error("[VR] Failed to setup backbuffer RTV (D3D12)");
            return;
        }

        spdlog::info("[VR] Created backbuffer RTV (D3D12)");
    }

    // oh well
    if (backbuffer_ctx.rtv_heap == nullptr || backbuffer_ctx.rtv_heap->Heap() == nullptr) {
        return;
    }

    // Clear the backbuffer
    backbuffer_ctx.commands.wait(0);
    const float clear_color[] = { 0.0f, 0.0f, 0.0f, 0.0f };
    backbuffer_ctx.commands.clear_rtv(backbuffer_ctx.texture.Get(), backbuffer_ctx.get_rtv(), clear_color, D3D12_RESOURCE_STATE_PRESENT);
    backbuffer_ctx.commands.execute();
}

void D3D12Component::on_post_present(VR* vr) {
    if (m_graphics_memory != nullptr) {
        auto& hook = g_framework->get_d3d12_hook();

        auto device = hook->get_device();
        auto command_queue = hook->get_command_queue();

        m_graphics_memory->Commit(command_queue);
    }

    // Clear the (real) backbuffer if VR is enabled. Otherwise it will flicker and all sorts of nasty things.
    if (vr->is_hmd_active()) {
        clear_backbuffer();
    }
}

void D3D12Component::on_reset(VR* vr) {
    m_mono_openvr_ready = false;
    m_world_was_ready = false;
    m_force_reset = true;

    auto runtime = vr->get_runtime();

    // Before anything is freed: a panel's own wait ends after 100 ms, so a late graphics card may still read from it.
    if (runtime->is_openxr() && runtime->loaded) {
        m_openxr.wait_for_all_copies();
    }

    for (auto& ctx : m_openvr.left_eye_tex) {
        ctx.reset();
    }

    for (auto& ctx : m_openvr.right_eye_tex) {
        ctx.reset();
    }

    for (auto& commands : m_generic_commands) {
        commands.reset();
    }

    for (auto& commands : m_game_tex_commands) {
        commands.reset();
    }

    for (auto& backbuffer : m_backbuffer_textures) {
        backbuffer.reset();
    }

    for (auto & screen : m_2d_screen_tex) {
        screen.reset();
    }

    m_openvr.ui_tex.reset();
    m_game_ui_tex.reset();
    m_game_tex.reset();
    m_scene_capture_tex.reset();
    m_backbuffer_batch.reset();
    m_game_batch.reset();
    m_ui_batch_alpha_invert.reset();
    m_graphics_memory.reset();

    if (runtime->is_openxr() && runtime->loaded) {
        wuwa_hand::Renderer::get().reset12();

        auto& rt_pool = vr->get_render_target_pool_hook();
        ComPtr<ID3D12Resource> scene_depth_tex{rt_pool->get_texture<ID3D12Resource>(L"SceneDepthZ")};

        bool needs_depth_resize = false;

        if (scene_depth_tex != nullptr) {
            const auto desc = scene_depth_tex->GetDesc();
            needs_depth_resize = vr->m_openxr->needs_depth_resize(desc.Width, desc.Height);

            if (needs_depth_resize) {
                spdlog::info("[VR] SceneDepthZ needs resize ({}x{})", desc.Width, desc.Height);
            }
        }


        if (m_openxr.last_resolution[0] != vr->get_hmd_width() || m_openxr.last_resolution[1] != vr->get_hmd_height() ||
            vr->m_openxr->swapchains.empty() ||
            g_framework->get_d3d12_rt_size()[0] != vr->m_openxr->swapchains[(uint32_t)runtimes::OpenXR::SwapchainIndex::UI].width ||
            g_framework->get_d3d12_rt_size()[1] != vr->m_openxr->swapchains[(uint32_t)runtimes::OpenXR::SwapchainIndex::UI].height ||
            m_last_afr_state != vr->is_using_afr() ||
            needs_depth_resize)
        {
            m_openxr.retry_ms = 0;
            if (const auto error = m_openxr.create_swapchains()) {
                spdlog::error("[VR] Could not make the OpenXR swapchains: {}", *error);
                m_openxr.plan_retry(vr->is_using_afr());
            }
            m_last_afr_state = vr->is_using_afr();
        }

        // end the frame before something terrible happens
        //vr->m_openxr.synchronize_frame();
        //vr->m_openxr.begin_frame();
        //vr->m_openxr.end_frame();
    }

    m_prev_backbuffer.Reset();
    m_openvr.texture_counter = 0;
}

bool D3D12Component::setup() {
    SPDLOG_INFO_EVERY_N_SEC(1, "[VR] Setting up d3d12 textures...");

    auto vr = VR::get();
    on_reset(vr.get());
    
    m_prev_backbuffer.Reset();

    auto& hook = g_framework->get_d3d12_hook();

    auto device = hook->get_device();
    auto swapchain = hook->get_swap_chain();

    ComPtr<ID3D12Resource> backbuffer{};

    auto ue4_texture = vr->m_fake_stereo_hook->get_render_target_manager()->get_render_target();

    if (ue4_texture != nullptr) {
        backbuffer = (ID3D12Resource*)ue4_texture->get_native_resource();
    }

    ComPtr<ID3D12Resource> real_backbuffer{};
    if (FAILED(swapchain->GetBuffer(swapchain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&real_backbuffer)))) {
        spdlog::error("[VR] Failed to get real back buffer (D3D12).");
        return false;
    }

    if (vr->is_extreme_compatibility_mode_enabled()) {
        backbuffer = real_backbuffer;
    }

    if (backbuffer == nullptr) {
        SPDLOG_ERROR_EVERY_N_SEC(1, "[VR] Failed to get back buffer (D3D12).");
        return false;
    }

    if (m_graphics_memory == nullptr) {
        m_graphics_memory = std::make_unique<DirectX::DX12::GraphicsMemory>(device);
    }

    const auto real_backbuffer_desc = real_backbuffer->GetDesc();

    auto backbuffer_desc = backbuffer->GetDesc();

    spdlog::info("[VR] D3D12 Real backbuffer width: {}, height: {}, format: {}", real_backbuffer_desc.Width, real_backbuffer_desc.Height, (uint32_t)real_backbuffer_desc.Format);

    backbuffer_desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    backbuffer_desc.Flags &= ~D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;
    backbuffer_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;

    if (!vr->is_extreme_compatibility_mode_enabled()) {
        backbuffer_desc.Width /= 2; // The texture we get from UE is both eyes combined. we will copy the regions later.
    }

    spdlog::info("[VR] D3D12 RT width: {}, height: {}, format: {}", backbuffer_desc.Width, backbuffer_desc.Height, (uint32_t)backbuffer_desc.Format);

    D3D12_HEAP_PROPERTIES heap_props{};
    heap_props.Type = D3D12_HEAP_TYPE_DEFAULT;
    heap_props.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    heap_props.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

    if (vr->is_using_2d_screen()) {
        auto screen_desc = backbuffer_desc;
        screen_desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        screen_desc.Flags &= ~D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;

        screen_desc.Width = (uint32_t)g_framework->get_d3d12_rt_size().x;
        screen_desc.Height = (uint32_t)g_framework->get_d3d12_rt_size().y;

        for (auto& context : m_2d_screen_tex) {
            ComPtr<ID3D12Resource> screen_tex{};
            if (FAILED(device->CreateCommittedResource(&heap_props, D3D12_HEAP_FLAG_NONE, &screen_desc, ENGINE_SRC_COLOR, nullptr,
                    IID_PPV_ARGS(&screen_tex)))) {
                spdlog::error("[VR] Failed to create 2D screen texture.");
                continue;
            }

            screen_tex->SetName(L"2D Screen Texture");

            if (!context.setup(device, screen_tex.Get(), DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM, L"2D Screen")) {
                spdlog::error("[VR] Failed to setup 2D screen context.");
                continue;
            }
        }
    }

    if (vr->get_runtime()->is_openvr()) {
        for (auto& ctx : m_openvr.left_eye_tex) {
            if (FAILED(device->CreateCommittedResource(&heap_props, D3D12_HEAP_FLAG_NONE, &backbuffer_desc, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr,
                    IID_PPV_ARGS(&ctx.texture)))) {
                spdlog::error("[VR] Failed to create left eye texture.");
                return false;
            }

            ctx.texture->SetName(L"OpenVR Left Eye Texture");
            if (!ctx.commands.setup(L"OpenVR Left Eye")) {
                spdlog::error("[VR] Failed to setup left eye context.");
                return false;
            }

            if (!ctx.create_rtv(device, backbuffer_desc.Format)) {
                spdlog::error("[VR] Failed to create left eye window RTV.");
                return false;
            }
        }

        for (auto& ctx : m_openvr.right_eye_tex) {
            if (FAILED(device->CreateCommittedResource(&heap_props, D3D12_HEAP_FLAG_NONE, &backbuffer_desc, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr,
                    IID_PPV_ARGS(&ctx.texture)))) {
                spdlog::error("[VR] Failed to create right eye texture.");
                return false;
            }

            ctx.texture->SetName(L"OpenVR Right Eye Texture");
            if (!ctx.commands.setup(L"OpenVR Right Eye")) {
                spdlog::error("[VR] Failed to setup right eye context.");
                return false;
            }

            if (!ctx.create_rtv(device, backbuffer_desc.Format)) {
                spdlog::error("[VR] Failed to create right eye window RTV.");
                return false;
            }
        }

        // Set up the UI texture. it's the desktop resolution.
        auto ui_desc = backbuffer_desc;
        ui_desc.Width = (uint32_t)g_framework->get_d3d12_rt_size().x;
        ui_desc.Height = (uint32_t)g_framework->get_d3d12_rt_size().y;

        ComPtr<ID3D12Resource> ui_tex{};
        if (FAILED(device->CreateCommittedResource(&heap_props, D3D12_HEAP_FLAG_NONE, &ui_desc, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr,
                IID_PPV_ARGS(&ui_tex)))) {
            spdlog::error("[VR] Failed to create UI texture.");
            return false;
        }

        ui_tex->SetName(L"OpenVR UI Texture");

        if (!m_openvr.ui_tex.setup(device, ui_tex.Get(), DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM, L"OpenVR UI")) {
            spdlog::error("[VR] Failed to setup OpenVR UI context.");
            return false;
        }
    }

    for (auto& commands : m_generic_commands) {
        if (!commands.setup(L"Generic commands")) {
            return false;
        }
    }

    if (!vr->is_extreme_compatibility_mode_enabled()) {
        m_backbuffer_size[0] = backbuffer_desc.Width * 2;
    } else {
        m_backbuffer_size[0] = backbuffer_desc.Width;
    }

    m_backbuffer_size[1] = backbuffer_desc.Height;

    m_backbuffer_batch = setup_sprite_batch_pso(real_backbuffer_desc.Format);
    m_game_batch = setup_sprite_batch_pso(backbuffer_desc.Format);

    // Custom blend state to flip the alpha in-place of the UI texture without an intermediate render target
    {
        DirectX::SpriteBatchPipelineStateDescription invert_alpha_in_place_pd{DirectX::RenderTargetState{backbuffer_desc.Format, DXGI_FORMAT_UNKNOWN}};

        auto& bd = invert_alpha_in_place_pd.blendDesc;
        auto& bdrt = bd.RenderTarget[0];
        bdrt.BlendEnable = TRUE;

        bdrt.SrcBlend = D3D12_BLEND_ONE;
        bdrt.DestBlend = D3D12_BLEND_ZERO;
        bdrt.BlendOp = D3D12_BLEND_OP_ADD;

        bdrt.SrcBlendAlpha = D3D12_BLEND_ONE;
        bdrt.DestBlendAlpha = D3D12_BLEND_ZERO;
        bdrt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        bdrt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

        m_ui_batch_alpha_invert = setup_sprite_batch_pso(
            backbuffer_desc.Format, 
            alpha_luminance_sprite_ps_SpritePixelShader, 
            alpha_luminance_sprite_ps_SpriteVertexShader, 
            invert_alpha_in_place_pd
        );
    }

    spdlog::info("[VR] d3d12 textures have been setup");
    m_force_reset = false;

    return true;
}

void D3D12Component::OpenXR::initialize(XrSessionCreateInfo& session_info) {
    std::scoped_lock _{this->mtx};

	auto& hook = g_framework->get_d3d12_hook();

    auto device = hook->get_device();
    auto command_queue = hook->get_command_queue();

    this->binding.device = device;
    this->binding.queue = command_queue;

    spdlog::info("[VR] Searching for xrGetD3D12GraphicsRequirementsKHR...");
    PFN_xrGetD3D12GraphicsRequirementsKHR fn = nullptr;
    xrGetInstanceProcAddr(VR::get()->m_openxr->instance, "xrGetD3D12GraphicsRequirementsKHR", (PFN_xrVoidFunction*)(&fn));

    XrGraphicsRequirementsD3D12KHR gr{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR};
    gr.adapterLuid = device->GetAdapterLuid();
    gr.minFeatureLevel = D3D_FEATURE_LEVEL_11_0;

    spdlog::info("[VR] Calling xrGetD3D12GraphicsRequirementsKHR");
    fn(VR::get()->m_openxr->instance, VR::get()->m_openxr->system, &gr);

    session_info.next = &this->binding;
}

std::optional<std::string> D3D12Component::OpenXR::create_swapchains() {
    std::scoped_lock _{this->mtx};

    spdlog::info("[VR] Creating OpenXR swapchains for D3D12");

    this->destroy_swapchains();
    
    auto& hook = g_framework->get_d3d12_hook();
    auto device = hook->get_device();
    auto swapchain = hook->get_swap_chain();

    ComPtr<ID3D12Resource> backbuffer{};

    auto vr = VR::get();
    bool has_actual_vr_backbuffer = false;

    if (vr != nullptr && vr->m_fake_stereo_hook != nullptr) {
        auto ue4_texture = vr->m_fake_stereo_hook->get_render_target_manager()->get_render_target();

        if (ue4_texture != nullptr) {
            backbuffer = (ID3D12Resource*)ue4_texture->get_native_resource();
            has_actual_vr_backbuffer = backbuffer != nullptr;
        }
    }
    
    // Get the existing backbuffer
    // so we can get the format and stuff.
    if (backbuffer == nullptr && FAILED(swapchain->GetBuffer(swapchain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&backbuffer)))) {
        spdlog::error("[VR] Failed to get back buffer.");
        return "Failed to get back buffer.";
    }

    D3D12_HEAP_PROPERTIES heap_props{};
    heap_props.Type = D3D12_HEAP_TYPE_DEFAULT;
    heap_props.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    heap_props.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

    auto backbuffer_desc = backbuffer->GetDesc();
    auto& openxr = vr->m_openxr;

    this->contexts.clear();

    auto create_swapchain = [&](uint32_t i, const XrSwapchainCreateInfo& swapchain_create_info, const D3D12_RESOURCE_DESC& desc) -> std::optional<std::string> {
        // Create the swapchain.
        runtimes::OpenXR::Swapchain swapchain{};
        swapchain.width = swapchain_create_info.width;
        swapchain.height = swapchain_create_info.height;

        if (xrCreateSwapchain(openxr->session, &swapchain_create_info, &swapchain.handle) != XR_SUCCESS) {
            spdlog::error("[VR] D3D12: Failed to create swapchain.");
            return "Failed to create swapchain.";
        }

        vr->m_openxr->swapchains[i] = swapchain;

        uint32_t image_count{};
        auto result = xrEnumerateSwapchainImages(swapchain.handle, 0, &image_count, nullptr);

        if (result != XR_SUCCESS) {
            spdlog::error("[VR] Failed to enumerate swapchain images.");
            return "Failed to enumerate swapchain images.";
        }

        SPDLOG_INFO("[VR] Runtime wants {} images for swapchain {}", image_count, i);

        auto& ctx = this->contexts[i];
        ctx.window_rtv_format = static_cast<DXGI_FORMAT>(swapchain_create_info.format);

        ctx.textures.clear();
        ctx.textures.resize(image_count);
        ctx.texture_contexts.clear();
        ctx.texture_contexts.resize(image_count);

        for (uint32_t j = 0; j < image_count; ++j) {
            ctx.textures[j] = {XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR};
            ctx.texture_contexts[j] = std::make_unique<d3d12::TextureContext>();
            ctx.texture_contexts[j]->commands.setup((std::wstring{L"OpenXR commands "} + std::to_wstring(i) + L" " + std::to_wstring(j)).c_str());
        }

        result = xrEnumerateSwapchainImages(swapchain.handle, image_count, &image_count, (XrSwapchainImageBaseHeader*)&ctx.textures[0]);
        
        if (result != XR_SUCCESS) {
            spdlog::error("[VR] Failed to enumerate swapchain images after texture creation.");
            return "Failed to enumerate swapchain images after texture creation.";
        }

        for (uint32_t j = 0; j < image_count; ++j) {
            ctx.textures[j].texture->AddRef();
            const auto ref_count = ctx.textures[j].texture->Release();

            spdlog::info("[VR] AFTER Swapchain texture {} {} ref count: {}", i, j, ref_count);
        }

        // Normal color swapchains are copied to first and then may receive the
        // room-anchored window draw before they are released to OpenXR. Keep a
        // separate RTV descriptor per swapchain image so an in-flight command
        // list never observes an overwritten descriptor. Static images keep
        // using the one-shot initialization path below, and depth images must
        // not receive an RTV.
        const auto is_window_color =
            i == static_cast<uint32_t>(runtimes::OpenXR::SwapchainIndex::DOUBLE_WIDE) ||
            i == static_cast<uint32_t>(runtimes::OpenXR::SwapchainIndex::AFR_LEFT_EYE) ||
            i == static_cast<uint32_t>(runtimes::OpenXR::SwapchainIndex::AFR_RIGHT_EYE);
        if (is_window_color &&
            (swapchain_create_info.createFlags & XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT) == 0 &&
            (desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) == 0) {
            for (uint32_t j = 0; j < image_count; ++j) {
                auto& texture_ctx = ctx.texture_contexts[j];
                texture_ctx->texture = ctx.textures[j].texture;

                if (!texture_ctx->create_rtv(device, (DXGI_FORMAT)swapchain_create_info.format)) {
                    spdlog::error("[VR] Failed to create persistent RTV for swapchain {} image {}.", i, j);
                }

                texture_ctx->texture.Reset();
            }
        }

        if (swapchain_create_info.createFlags & XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT) {
            for (uint32_t j = 0; j < image_count; ++j) {
                XrSwapchainImageAcquireInfo acquire_info{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
                XrSwapchainImageWaitInfo wait_info{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                wait_info.timeout = XR_INFINITE_DURATION;
                XrSwapchainImageReleaseInfo release_info{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};

                uint32_t index{};
                xrAcquireSwapchainImage(swapchain.handle, &acquire_info, &index);
                xrWaitSwapchainImage(swapchain.handle, &wait_info);

                auto& texture_ctx = ctx.texture_contexts[index];
                texture_ctx->texture = ctx.textures[index].texture;

                // Depth stencil textures don't need an RTV.
                if ((desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) == 0) {
                    if (ctx.texture_contexts[index]->create_rtv(device, (DXGI_FORMAT)swapchain_create_info.format)) {
                        const float clear_color[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                        texture_ctx->commands.clear_rtv(ctx.textures[index].texture, texture_ctx->get_rtv(), clear_color, D3D12_RESOURCE_STATE_RENDER_TARGET);
                        texture_ctx->commands.execute();
                        texture_ctx->commands.wait(100);
                    } else {
                        spdlog::error("[VR] Failed to create RTV for swapchain image {}.", index);
                    }
                }

                texture_ctx->texture.Reset();
                texture_ctx->rtv_heap.reset();

                xrReleaseSwapchainImage(swapchain.handle, &release_info);
            }
        }

        return std::nullopt;
    };

    const auto double_wide_multiple = vr->is_using_afr() ? 1 : 2;

    XrSwapchainCreateInfo standard_swapchain_create_info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    standard_swapchain_create_info.arraySize = 1;
    standard_swapchain_create_info.format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    standard_swapchain_create_info.width = vr->get_hmd_width() * double_wide_multiple;
    standard_swapchain_create_info.height = vr->get_hmd_height();
    standard_swapchain_create_info.mipCount = 1;
    standard_swapchain_create_info.faceCount = 1;
    standard_swapchain_create_info.sampleCount = backbuffer_desc.SampleDesc.Count;
    standard_swapchain_create_info.usageFlags = XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;

    auto hmd_desc = backbuffer_desc;
    hmd_desc.Width = vr->get_hmd_width() * double_wide_multiple;
    hmd_desc.Height = vr->get_hmd_height();
    hmd_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;

    hmd_desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    hmd_desc.Flags &= ~D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;

    // Above is outdated, we will just use a double wide texture
    if (!vr->is_using_afr()) {
        spdlog::info("[VR] Creating double wide swapchain for eyes");
        spdlog::info("[VR] Width: {}", vr->get_hmd_width() * 2);
        spdlog::info("[VR] Height: {}", vr->get_hmd_height());

        if (auto err = create_swapchain((uint32_t)runtimes::OpenXR::SwapchainIndex::DOUBLE_WIDE, standard_swapchain_create_info, hmd_desc)) {
            return err;
        }
    } else {
        spdlog::info("[VR] Creating AFR swapchain for eyes");
        spdlog::info("[VR] Width: {}", vr->get_hmd_width());
        spdlog::info("[VR] Height: {}", vr->get_hmd_height());

        spdlog::info("[VR] Creating AFR left eye swapchain");
        if (auto err = create_swapchain((uint32_t)runtimes::OpenXR::SwapchainIndex::AFR_LEFT_EYE, standard_swapchain_create_info, hmd_desc)) {
            return err;
        }

        spdlog::info("[VR] Creating AFR right eye swapchain");
        if (auto err = create_swapchain((uint32_t)runtimes::OpenXR::SwapchainIndex::AFR_RIGHT_EYE, standard_swapchain_create_info, hmd_desc)) {
            return err;
        }
    }

    auto virtual_desktop_dummy_desc = backbuffer_desc;
    auto virtual_desktop_dummy_swapchain_create_info = standard_swapchain_create_info;

    virtual_desktop_dummy_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    virtual_desktop_dummy_desc.Width = 4;
    virtual_desktop_dummy_desc.Height = 4;
    virtual_desktop_dummy_swapchain_create_info.width = 4;
    virtual_desktop_dummy_swapchain_create_info.height = 4;
    virtual_desktop_dummy_swapchain_create_info.createFlags = XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT; // so we dont need to acquire/release/wait

    // The virtual desktop dummy texture
    if (auto err = create_swapchain((uint32_t)runtimes::OpenXR::SwapchainIndex::DUMMY_VIRTUAL_DESKTOP, virtual_desktop_dummy_swapchain_create_info, virtual_desktop_dummy_desc)) {
        return err;
    }

    auto desktop_rt_swapchain_create_info = standard_swapchain_create_info;
    desktop_rt_swapchain_create_info.format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    desktop_rt_swapchain_create_info.width = g_framework->get_d3d12_rt_size().x;
    desktop_rt_swapchain_create_info.height = g_framework->get_d3d12_rt_size().y;

    auto desktop_rt_desc = backbuffer_desc;
    desktop_rt_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    desktop_rt_desc.Width = g_framework->get_d3d12_rt_size().x;
    desktop_rt_desc.Height = g_framework->get_d3d12_rt_size().y;

    desktop_rt_desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    desktop_rt_desc.Flags &= ~D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;

    // The UI texture
    if (auto err = create_swapchain((uint32_t)runtimes::OpenXR::SwapchainIndex::UI, desktop_rt_swapchain_create_info, desktop_rt_desc)) {
        return err;
    }

    if (auto err = create_swapchain((uint32_t)runtimes::OpenXR::SwapchainIndex::UI_RIGHT, desktop_rt_swapchain_create_info, desktop_rt_desc)) {
        return err;
    }

    if (auto err = create_swapchain((uint32_t)runtimes::OpenXR::SwapchainIndex::FRAMEWORK_UI, desktop_rt_swapchain_create_info, desktop_rt_desc)) {
        return err;
    }

    // Depth textures
    // Only while the option is on: at 3292 pixels an eye the three images take up to 500 MB that nothing uses otherwise.
    this->made_depth_with_null_defaults = false;
    if (vr->is_depth_enabled() && vr->get_openxr_runtime()->is_depth_allowed()) {
        // Even when using AFR, the depth tex is always the size of a double wide.
        // That's kind of unfortunate in terms of how many copies we have to do but whatever.
        auto depth_swapchain_create_info = standard_swapchain_create_info;
        depth_swapchain_create_info.format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
        depth_swapchain_create_info.createFlags = 0;
        depth_swapchain_create_info.usageFlags = XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_MUTABLE_FORMAT_BIT;
        depth_swapchain_create_info.width = vr->get_hmd_width() * 2;
        depth_swapchain_create_info.height = vr->get_hmd_height();

        auto depth_desc = backbuffer_desc;
        depth_desc.Format = DXGI_FORMAT_R32G8X24_TYPELESS;
        //depth_desc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        depth_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        depth_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        depth_desc.DepthOrArraySize = 1;

        depth_desc.Flags &= ~D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;

        depth_desc.Width = vr->get_hmd_width() * 2;
        depth_desc.Height = vr->get_hmd_height();

        auto& rt_pool = vr->get_render_target_pool_hook();
        auto depth_tex = rt_pool->get_texture<ID3D12Resource>(L"SceneDepthZ");

        if (depth_tex != nullptr) {
            this->made_depth_with_null_defaults = false;
            depth_desc = depth_tex->GetDesc();

            if (depth_desc.Format == DXGI_FORMAT_R24G8_TYPELESS) {
                depth_swapchain_create_info.format = DXGI_FORMAT_D24_UNORM_S8_UINT;
            }

            spdlog::info("[VR] Depth texture size: {}x{}", depth_desc.Width, depth_desc.Height);
            spdlog::info("[VR] Depth texture format: {}", (uint32_t)depth_desc.Format);
            spdlog::info("[VR] Depth texture flags: {}", (uint32_t)depth_desc.Flags);

            if (depth_desc.Width > hmd_desc.Width || depth_desc.Height > hmd_desc.Height) {
                spdlog::info("[VR] Depth texture is larger than the HMD");
                //depth_desc.Width = hmd_desc.Width;
                //depth_desc.Height = hmd_desc.Height;
            }

            depth_desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
            depth_desc.Flags &= ~D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;

            depth_swapchain_create_info.width = depth_desc.Width;
            depth_swapchain_create_info.height = depth_desc.Height;
        } else {
            this->made_depth_with_null_defaults = true;
            spdlog::error("[VR] Depth texture is null! Using default values");
            depth_desc.Width = vr->get_hmd_width() * 2;
            depth_desc.Height = vr->get_hmd_height();
        }

        if (!vr->is_using_afr()) {
            spdlog::info("[VR] Creating double wide depth swapchain");
            if (auto err = create_swapchain((uint32_t)runtimes::OpenXR::SwapchainIndex::DEPTH, depth_swapchain_create_info, depth_desc)) {
                return err;
            }
        } else {
            spdlog::info("[VR] Creating AFR depth swapchain");
            spdlog::info("[VR] Creating AFR left eye depth swapchain");
            if (auto err = create_swapchain((uint32_t)runtimes::OpenXR::SwapchainIndex::AFR_DEPTH_LEFT_EYE, depth_swapchain_create_info, depth_desc)) {
                return err;
            }

            spdlog::info("[VR] Creating AFR right eye depth swapchain");
            if (auto err = create_swapchain((uint32_t)runtimes::OpenXR::SwapchainIndex::AFR_DEPTH_RIGHT_EYE, depth_swapchain_create_info, depth_desc)) {
                return err;
            }
        }
    }

    this->last_resolution = {vr->get_hmd_width(), vr->get_hmd_height()};

    return std::nullopt;
}

void D3D12Component::OpenXR::destroy_swapchains() {
    std::scoped_lock _{this->mtx};

    if (this->contexts.empty()) {
        return;
    }
    
    auto& vr = VR::get();
    std::scoped_lock __{vr->m_openxr->swapchain_mtx};

    spdlog::info("[VR] Destroying swapchains.");

    this->forget_panels();
    this->wait_for_all_copies();
    wuwa_hand::Renderer::get().reset12();

    for (auto& it : this->contexts) {
        auto& ctx = it.second;
        const auto i = it.first;

        //ctx.texture_contexts.clear();
        for (auto& texture_context : ctx.texture_contexts) {
            if (texture_context != nullptr) {
                texture_context->reset();
            }
        }

        ctx.texture_contexts.clear();

        std::vector<ID3D12Resource*> needs_release{};

        for (auto& tex : ctx.textures) {
            if (tex.texture != nullptr) {
                tex.texture->AddRef();
                needs_release.push_back(tex.texture);
            }
        }

        if (vr->m_openxr->swapchains.contains(i)) {
            const auto result = xrDestroySwapchain(vr->m_openxr->swapchains[i].handle);

            if (result != XR_SUCCESS) {
                spdlog::error("[VR] Failed to destroy swapchain {}.", i);
            } else {
                spdlog::info("[VR] Destroyed swapchain {}.", i);
            }
        } else {
            spdlog::error("[VR] Swapchain {} does not exist.", i);
        }

        for (auto& tex : needs_release) {
            if (const auto ref_count = tex->Release(); ref_count != 0) {
                spdlog::info("[VR] Memory leak detected in swapchain texture {} ({} refs)", i, ref_count);
            } else {
                spdlog::info("[VR] Swapchain texture {} released.", i);
            }
        }
        
        ctx.textures.clear();
    }

    this->contexts.clear();
    vr->m_openxr->swapchains.clear();
}

bool D3D12Component::OpenXR::release_image(uint32_t swapchain_idx, SwapchainContext& ctx) {
    auto vr = VR::get();
    const auto& swapchain = vr->m_openxr->swapchains[swapchain_idx];
    XrSwapchainImageReleaseInfo release_info{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    auto result = xrReleaseSwapchainImage(swapchain.handle, &release_info);

    // SteamVR shenanigans.
    if (result == XR_ERROR_RUNTIME_FAILURE) {
        spdlog::error("[VR] xrReleaseSwapchainImage failed: {}", vr->m_openxr->get_result_string(result));
        spdlog::info("[VR] Attempting to correct...");

        XrSwapchainImageWaitInfo wait_info{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait_info.timeout = 100'000'000; // 100 ms: this also runs while the session closes, perhaps with SteamVR gone
        result = xrWaitSwapchainImage(swapchain.handle, &wait_info);

        if (result != XR_SUCCESS) {
            spdlog::error("[VR] xrWaitSwapchainImage failed: {}", vr->m_openxr->get_result_string(result));
        }

        for (auto& texture_ctx : ctx.texture_contexts) {
            texture_ctx->commands.wait(INFINITE);
        }

        result = xrReleaseSwapchainImage(swapchain.handle, &release_info);
    }

    if (result != XR_SUCCESS) {
        spdlog::error("[VR] xrReleaseSwapchainImage failed: {}", vr->m_openxr->get_result_string(result));
        return false;
    }

    ctx.num_textures_acquired--;
    return true;
}

bool D3D12Component::OpenXR::made(runtimes::OpenXR::SwapchainIndex index) const {
    const auto it = this->contexts.find(static_cast<uint32_t>(index));
    return it != this->contexts.end() && !it->second.textures.empty() && it->second.textures.front().texture != nullptr;
}

bool D3D12Component::OpenXR::depth_made(bool afr) const {
    using Index = runtimes::OpenXR::SwapchainIndex;
    return afr ? made(Index::AFR_DEPTH_LEFT_EYE) && made(Index::AFR_DEPTH_RIGHT_EYE) : made(Index::DEPTH);
}

void D3D12Component::OpenXR::plan_retry(bool afr) {
    using Index = runtimes::OpenXR::SwapchainIndex;
    const auto after = wuwa_panel_release::retry_after_ms(
        afr ? made(Index::AFR_LEFT_EYE) && made(Index::AFR_RIGHT_EYE) : made(Index::DOUBLE_WIDE),
        made(Index::UI) && made(Index::UI_RIGHT) && made(Index::FRAMEWORK_UI));
    if (after == 0) return;
    this->last_resolution = {}; // on_reset makes them again only when this differs
    this->retry_ms = GetTickCount64() + after;
    spdlog::warn("[VR] Trying to make the OpenXR swapchains again in {} s", after / 1000);
}

bool D3D12Component::OpenXR::give_back_images(uint32_t swapchain_idx, SwapchainContext& ctx) {
    if (ctx.num_textures_acquired == 0) return true;

    auto vr = VR::get();
    const auto handle = vr->m_openxr->swapchains[swapchain_idx].handle;
    XrResult last_result{XR_SUCCESS}; // not "last": the log macro below has one of its own
    const auto answer = [&last_result](XrResult result) {
        last_result = result;
        return result == XR_SUCCESS ? wuwa_panel_release::Answer::done :
            result == XR_ERROR_CALL_ORDER_INVALID ? wuwa_panel_release::Answer::not_ours : wuwa_panel_release::Answer::failed;
    };
    const auto count = ctx.num_textures_acquired;
    const bool back = wuwa_panel_release::give_back(ctx.num_textures_acquired,
        [&] {
            XrSwapchainImageReleaseInfo info{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
            return answer(xrReleaseSwapchainImage(handle, &info));
        },
        [&] {
            XrSwapchainImageWaitInfo info{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
            info.timeout = 100'000'000;
            return answer(xrWaitSwapchainImage(handle, &info));
        });
    if (back) {
        spdlog::info("[VR] Gave back {} image(s) of swapchain {} that an earlier frame could not hand over", count, swapchain_idx);
        ctx.failed_returns = 0;
        return true;
    }

    SPDLOG_ERROR_EVERY_N_SEC(1, "[VR] The runtime does not take back an image of swapchain {}: {}", swapchain_idx,
        vr->m_openxr->get_result_string(last_result));
    if (wuwa_panel_release::make_again(ctx.failed_returns, GetTickCount64(), this->remade_ms)) {
        spdlog::warn("[VR] Making the OpenXR swapchains again: {} frames without swapchain {}",
            wuwa_panel_release::refused_frames, swapchain_idx);
        this->last_resolution = {}; // on_reset makes them again only when this differs
        vr->reinitialize_renderer(); // at the start of the next frame
    }
    return false;
}

void D3D12Component::OpenXR::finish_panel(d3d12::CommandContext& commands) {
    const auto started = std::chrono::steady_clock::now();
    commands.wait(100);
    const auto ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - started).count();
    screen_wait.add(ms, commands.waiting_for_fence);
    if (screen_wait.count >= 300) {
        spdlog::info("[WuWaScreenWait] shown={} panels={} average_ms={:.2f} longest_ms={:.2f} timeouts={}",
            panel_release == wuwa_panel_release::When::NextFrame ? "next_frame" : "same_frame",
            screen_wait.count, screen_wait.total_ms / screen_wait.count, screen_wait.longest_ms, screen_wait.timeouts);
        screen_wait = {};
    }
}

void D3D12Component::OpenXR::release_held_panels() {
    std::scoped_lock _{this->mtx};

    for (auto& [index, ctx] : this->contexts) {
        if (!ctx.held_image) continue;
        const auto image = *ctx.held_image;
        ctx.held_image.reset();
        if (image < ctx.texture_contexts.size() && ctx.texture_contexts[image] != nullptr) {
            this->finish_panel(ctx.texture_contexts[image]->commands);
        }
        ctx.panel_shown = this->release_image(index, ctx);
    }
}

void D3D12Component::OpenXR::forget_panels() {
    std::scoped_lock _{this->mtx};

    this->release_held_panels();
    for (auto& entry : this->contexts) entry.second.panel_shown = false;
    this->panel_release = wuwa_panel_release::When::AtOnce;
}

void D3D12Component::OpenXR::begin_panels(bool screen, bool mono, bool alternate, bool settling) {
    std::scoped_lock _{this->mtx};

    this->release_held_panels();
    this->panels_settling = settling;

    // The runtime orders its reads after our copies on the queue it was given at the start of the session.
    const auto queue = g_framework->get_d3d12_hook()->get_command_queue();
    if (!this->queue_mismatch_logged && queue != this->binding.queue) {
        this->queue_mismatch_logged = true;
        spdlog::warn("[WuWaScreenWait] the copies run on another queue ({:x}) than the headset session's ({:x})",
            (uintptr_t)queue, (uintptr_t)this->binding.queue);
    }

    const auto shown = [this](runtimes::OpenXR::SwapchainIndex index) {
        const auto it = this->contexts.find((uint32_t)index);
        return it != this->contexts.end() && it->second.panel_shown;
    };
    const auto images = [this](runtimes::OpenXR::SwapchainIndex index) {
        const auto it = this->contexts.find((uint32_t)index);
        return it != this->contexts.end() ? it->second.textures.size() : size_t{};
    };
    const auto left = images(runtimes::OpenXR::SwapchainIndex::UI);
    const auto right = mono ? left : images(runtimes::OpenXR::SwapchainIndex::UI_RIGHT);
    auto vr = VR::get();
    this->panel_release = wuwa_panel_release::when({
        .screen = screen,
        .alternate = alternate,
        .wait_on = vr->is_wuwa_screen_wait_enabled(),
        .next_on = vr->is_wuwa_screen_next_frame_enabled(),
        .all_shown = shown(runtimes::OpenXR::SwapchainIndex::UI) && (mono || shown(runtimes::OpenXR::SwapchainIndex::UI_RIGHT)),
        .age_ms = GetTickCount64() - this->panels_drawn_ms,
        .settling = settling,
        .images = left < right ? left : right,
    });
}

void D3D12Component::OpenXR::copy(
    uint32_t swapchain_idx, 
    ID3D12Resource* resource, 
    std::optional<std::function<void(d3d12::CommandContext&, ID3D12Resource*)>> pre_commands, 
    std::optional<std::function<void(d3d12::CommandContext&)>> additional_commands, 
    D3D12_RESOURCE_STATES src_state, 
    D3D12_BOX* src_box) 
{
    std::scoped_lock _{this->mtx};

    auto vr = VR::get();

    if (vr->m_openxr->frame_state.shouldRender != XR_TRUE) {
        return;
    }

    if (!vr->m_openxr->frame_began) {
        if (vr->get_synchronize_stage() != VR::SynchronizeStage::VERY_LATE) {
            spdlog::error("[VR] OpenXR: Frame not begun when trying to copy.");
            return;
        }
    }

    if (!this->contexts.contains(swapchain_idx)) {
        spdlog::error("[VR] OpenXR: Trying to copy to swapchain {} but it doesn't exist.", swapchain_idx);
        return;
    }

    if (!vr->m_openxr->swapchains.contains(swapchain_idx)) {
        spdlog::error("[VR] OpenXR: Trying to copy to swapchain {} but it doesn't exist.", swapchain_idx);
        return;
    }

    // begin_panels has handed these over already; an image may never be acquired on top of one kept back.
    if (this->contexts[swapchain_idx].held_image) {
        this->release_held_panels();
    }

    const auto& swapchain = vr->m_openxr->swapchains[swapchain_idx];
    auto& ctx = this->contexts[swapchain_idx];
    ctx.panel_shown = false; // until this copy, or the next frame, hands a picture over
    if (!this->give_back_images(swapchain_idx, ctx)) {
        return;
    }

    // AFR/region submissions fill an entire runtime eye. A grow transition
    // might be within bounds yet still copy an obsolete smaller viewport.
    if (resource && src_box && (src_box->right < src_box->left || src_box->bottom < src_box->top ||
        uint64_t(src_box->right) - src_box->left != swapchain.width ||
        uint64_t(src_box->bottom) - src_box->top != swapchain.height)) {
        ctx.ever_acquired = false;
        SPDLOG_WARNING_EVERY_N_SEC(2, "[VR] Deferring region submission until source and XR extent agree ({})", swapchain_idx);
        return;
    }

    XrSwapchainImageAcquireInfo acquire_info{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};

    uint32_t texture_index{};
    auto result = xrAcquireSwapchainImage(swapchain.handle, &acquire_info, &texture_index);

    if (result == XR_ERROR_RUNTIME_FAILURE) {
        spdlog::error("[VR] xrAcquireSwapchainImage failed: {}", vr->m_openxr->get_result_string(result));
        spdlog::info("[VR] Attempting to correct...");

        for (auto& texture_ctx : ctx.texture_contexts) {
            texture_ctx->commands.reset();
            // A reset context has no command list or fence, and nothing made them again: this image, and with it
            // the screen or the whole view, stayed black until the next resolution change.
            const auto name = texture_ctx->commands.internal_name;
            texture_ctx->commands.setup(name.c_str());
        }

        texture_index = 0;
        result = xrAcquireSwapchainImage(swapchain.handle, &acquire_info, &texture_index);
    }


    if (result != XR_SUCCESS) {
        spdlog::error("[VR] xrAcquireSwapchainImage failed: {}", vr->m_openxr->get_result_string(result));
    } else {
        ctx.num_textures_acquired++;

        XrSwapchainImageWaitInfo wait_info{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        //wait_info.timeout = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::seconds(1)).count();
        wait_info.timeout = XR_INFINITE_DURATION;
        result = xrWaitSwapchainImage(swapchain.handle, &wait_info);

        if (result != XR_SUCCESS) {
            spdlog::error("[VR] xrWaitSwapchainImage failed: {}", vr->m_openxr->get_result_string(result));
        } else {
            auto& texture_ctx = ctx.texture_contexts[texture_index];
            texture_ctx->commands.wait(INFINITE);

            if (!texture_ctx->commands.ready()) {
                XrSwapchainImageReleaseInfo release_info{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                const auto release_result = xrReleaseSwapchainImage(swapchain.handle, &release_info);
                if (release_result == XR_SUCCESS) ctx.num_textures_acquired--;
                else spdlog::error("[VR] Failed to release image after command-context failure: {}",
                    vr->m_openxr->get_result_string(release_result));
                ctx.ever_acquired = false;
                return;
            }

            if (pre_commands) {
                (*pre_commands)(texture_ctx->commands, ctx.textures[texture_index].texture);
            }

            // We may simply just want to render to the render target directly
            // hence, a null resource is allowed.
            if (resource != nullptr) {
                if (src_box == nullptr) {
                    const auto is_depth = swapchain_idx == (uint32_t)runtimes::OpenXR::SwapchainIndex::DEPTH || 
                                        swapchain_idx == (uint32_t)runtimes::OpenXR::SwapchainIndex::AFR_DEPTH_LEFT_EYE || 
                                        swapchain_idx == (uint32_t)runtimes::OpenXR::SwapchainIndex::AFR_DEPTH_RIGHT_EYE;
                    const auto dst_state = is_depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET;

                    texture_ctx->commands.copy(
                        resource, 
                        ctx.textures[texture_index].texture, 
                        src_state, 
                        dst_state);
                } else {
                    texture_ctx->commands.copy_region(
                        resource, 
                        ctx.textures[texture_index].texture, src_box,
                        src_state, 
                        D3D12_RESOURCE_STATE_RENDER_TARGET);
                }
            }

            if (additional_commands) {
                (*additional_commands)(texture_ctx->commands);
            }

            const auto double_wide = (uint32_t)runtimes::OpenXR::SwapchainIndex::DOUBLE_WIDE;
            const auto left_eye = (uint32_t)runtimes::OpenXR::SwapchainIndex::AFR_LEFT_EYE;
            const auto right_eye = (uint32_t)runtimes::OpenXR::SwapchainIndex::AFR_RIGHT_EYE;
            if (swapchain_idx == double_wide || swapchain_idx == left_eye || swapchain_idx == right_eye) {
                const auto layout = swapchain_idx == double_wide ? WindowMode::Layout::DOUBLE_WIDE
                    : (swapchain_idx == left_eye ? WindowMode::Layout::LEFT_EYE : WindowMode::Layout::RIGHT_EYE);
                if (!vr->is_using_mono_theatre() && WindowMode::get()->draw_d3d12(texture_ctx->commands.cmd_list.Get(),
                        ctx.textures[texture_index].texture, texture_ctx->get_rtv(), layout,
                        D3D12_RESOURCE_STATE_RENDER_TARGET, ctx.window_rtv_format)) {
                    texture_ctx->commands.has_commands = true;
                }
                const auto hand_layout=swapchain_idx==double_wide?wuwa_hand::Layout::DoubleWide:
                    swapchain_idx==left_eye?wuwa_hand::Layout::Left:wuwa_hand::Layout::Right;
                const auto hand_sample=vr->m_openxr->hand_render_snapshot();
                if (wuwa_hand::Renderer::get().draw12(texture_ctx->commands.cmd_list.Get(),
                    ctx.textures[texture_index].texture,texture_ctx->get_rtv(),ctx.window_rtv_format,
                    hand_sample,hand_layout)) {
                    texture_ctx->commands.has_commands=true;
                    vr->m_openxr->hand_rendered(hand_sample.frame_generation);
                }
            }

            const bool submitted = texture_ctx->commands.execute();

            // Screens only. A 4.0 headset recording (23 Dec 2026, SteamVR 2.19.7) shows an older picture
            // coming back for one frame while the camera turns (A, B, A): 19 of 478 moving frames on the
            // stereo screen, none in full VR. That fits a panel image shown before this copy has run, which
            // is not proven, so VR_WuWaScreenWait can turn this off for comparison. The image is handed over
            // once its GPU work is done: now, or at the start of the next frame (WuWaPanelRelease.hpp).
            const bool is_panel = swapchain_idx == (uint32_t)runtimes::OpenXR::SwapchainIndex::UI ||
                swapchain_idx == (uint32_t)runtimes::OpenXR::SwapchainIndex::UI_RIGHT;
            const bool menu_settling = this->panels_settling && this->panel_release == wuwa_panel_release::When::AfterWait &&
                swapchain_idx == (uint32_t)runtimes::OpenXR::SwapchainIndex::FRAMEWORK_UI;
            const auto release = is_panel || menu_settling ? this->panel_release : wuwa_panel_release::When::AtOnce;
            if (is_panel) this->panels_drawn_ms = GetTickCount64();

            if (submitted && release == wuwa_panel_release::When::NextFrame) {
                ctx.held_image = texture_index;
                ctx.ever_acquired = true; // the layer shows the picture handed over last
                return;
            }

            if (submitted && release == wuwa_panel_release::When::AfterWait) {
                this->finish_panel(texture_ctx->commands);
            }

            if (!this->release_image(swapchain_idx, ctx)) {
                ctx.panel_shown = false;
                return;
            }

            ctx.panel_shown = submitted && release == wuwa_panel_release::When::AfterWait;
            // Releasing an acquired XR image does not prove that valid GPU
            // work reached it. A rejected/failed recording hides this layer
            // until a later successful copy instead of submitting stale data.
            ctx.ever_acquired = submitted;
        }
    }
}
} // namespace vrmod
