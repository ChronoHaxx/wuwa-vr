#pragma once

#include <chrono>
#include <span>

#include <d3d12.h>
#include <dxgi1_4.h>
#include <mutex>
#include <wrl.h>

#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#define XR_USE_GRAPHICS_API_D3D12
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <../../directxtk12-src/Inc/GraphicsMemory.h>
#include <../../directxtk12-src/Inc/SpriteBatch.h>
#include <../../directxtk12-src/Inc/DescriptorHeap.h>

#include "d3d12/CommandContext.hpp"
#include <utility/WuWaPanelRelease.hpp>
#include <utility/WuWaMemoryWatch.hpp>
#include <utility/WuWaViewCurtain.hpp>
#include <utility/WuWaSteadyView.hpp>
#include "d3d12/TextureContext.hpp"
#include "../WindowMode.hpp"

class VR;

namespace vrmod {
class D3D12Component {
public:
    bool is_mono_openvr_ready() const { return m_mono_openvr_ready; }
    D3D12Component() 
        : m_openvr{this}
    {

    }

    vr::EVRCompositorError on_frame(VR* vr);
    void on_post_present(VR* vr);
    void on_reset(VR* vr);

    void force_reset() { m_force_reset = true; }

    const auto& get_backbuffer_size() const { return m_backbuffer_size; }

    auto is_initialized() const { return m_openvr.left_eye_tex[0].texture != nullptr; }

    auto& openxr() { return m_openxr; }
    auto& get_openvr_ui_tex() { return m_openvr.ui_tex; }

private:
    bool setup();
    std::unique_ptr<DirectX::DX12::SpriteBatch> setup_sprite_batch_pso(
        DXGI_FORMAT output_format, 
        std::span<const uint8_t> vs = {}, std::span<const uint8_t> ps = {},
        std::optional<DirectX::SpriteBatchPipelineStateDescription> pd = std::nullopt
    );

    void draw_spectator_view(ID3D12GraphicsCommandList* command_list, bool is_right_eye_frame);
    // Graphics memory in the log after a switch of view, and while the card is full (WuWaMemoryWatch.hpp).
    void watch_memory(VR* vr);
    void clear_backbuffer();

    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    ComPtr<ID3D12Resource> m_prev_backbuffer{};
    std::array<d3d12::CommandContext, 3> m_generic_commands{};

    d3d12::TextureContext m_backbuffer_copy{};

    d3d12::TextureContext m_game_ui_tex{};
    d3d12::TextureContext m_game_tex{};
    d3d12::TextureContext m_scene_capture_tex{};
    std::array<d3d12::CommandContext, 3> m_game_tex_commands{};
    std::array<d3d12::TextureContext, 2> m_2d_screen_tex{};
    std::vector<std::unique_ptr<d3d12::TextureContext>> m_backbuffer_textures{};

    std::unique_ptr<DirectX::DX12::GraphicsMemory> m_graphics_memory{};
    std::unique_ptr<DirectX::DX12::SpriteBatch> m_backbuffer_batch{};
    wuwa_steady_view::Smoother m_steady_view{};
    std::unique_ptr<DirectX::DX12::SpriteBatch> m_game_batch{};
    std::unique_ptr<DirectX::DX12::SpriteBatch> m_ui_batch_alpha_invert{};

    ID3D12Resource* m_last_checked_native{nullptr};

    // Mimicking what OpenXR does.
    struct OpenVR {
        OpenVR(D3D12Component* p) : parent{p} {}
        
        d3d12::TextureContext& get_left() {
            auto& ctx = this->left_eye_tex[this->texture_counter % left_eye_tex.size()];

            return ctx;
        }

        d3d12::TextureContext& get_right() {
            auto& ctx = this->right_eye_tex[this->texture_counter % right_eye_tex.size()];

            return ctx;
        }

        d3d12::TextureContext& acquire_left() {
            auto& ctx = get_left();
            ctx.commands.wait(INFINITE);

            return ctx;
        }

        d3d12::TextureContext& acquire_right() {
            auto& ctx = get_right();
            ctx.commands.wait(INFINITE);

            return ctx;
        }

        void copy_left(ID3D12Resource* src, D3D12_RESOURCE_STATES src_state = D3D12_RESOURCE_STATE_PRESENT,
                bool mono_theatre = false) {
            auto& ctx = this->acquire_left();
            if (mono_theatre) {
                // The scene panel is already complete. Submit black behind it
                // even if the UI copy was unavailable; never sample/clear its source.
                constexpr float black[]{0.0f, 0.0f, 0.0f, 1.0f};
                ctx.commands.clear_rtv(ctx, black, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                ctx.commands.execute();
                return;
            }
            //ctx.commands.copy(src, ctx.texture.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            // Copy the left half of the backbuffer to the left eye texture.
            D3D12_BOX src_box{};
            src_box.left = 0;
            src_box.top = 0;
            src_box.right = parent->m_backbuffer_size[0] / 2;
            src_box.bottom = parent->m_backbuffer_size[1];
            src_box.front = 0;
            src_box.back = 1;
            ctx.commands.copy_region(src, ctx.texture.Get(), &src_box, src_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            WindowMode::get()->draw_d3d12(ctx.commands.cmd_list.Get(), ctx.texture.Get(), ctx.get_rtv(),
                WindowMode::Layout::LEFT_EYE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            ctx.commands.execute();
        }

        void copy_right(ID3D12Resource* src, D3D12_RESOURCE_STATES src_state = D3D12_RESOURCE_STATE_PRESENT,
                bool mono_theatre = false) {
            auto& ctx = this->acquire_right();
            if (mono_theatre) {
                // The scene panel is already complete. Submit black behind it
                // even if the UI copy was unavailable; never sample/clear its source.
                constexpr float black[]{0.0f, 0.0f, 0.0f, 1.0f};
                ctx.commands.clear_rtv(ctx, black, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                ctx.commands.execute();
                return;
            }
            //ctx.commands.copy(src, ctx.texture.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            // Copy the right half of the backbuffer to the right eye texture.
            D3D12_BOX src_box{};
            src_box.left = parent->m_backbuffer_size[0] / 2;
            src_box.top = 0;
            src_box.right = parent->m_backbuffer_size[0];
            src_box.bottom = parent->m_backbuffer_size[1];
            src_box.front = 0;
            src_box.back = 1;
            ctx.commands.copy_region(src, ctx.texture.Get(), &src_box, src_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            WindowMode::get()->draw_d3d12(ctx.commands.cmd_list.Get(), ctx.texture.Get(), ctx.get_rtv(),
                WindowMode::Layout::RIGHT_EYE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            ctx.commands.execute();
        }
        
        // For AFR
        void copy_left_to_right(ID3D12Resource* src, D3D12_RESOURCE_STATES src_state = D3D12_RESOURCE_STATE_PRESENT,
                bool mono_theatre = false) {
            auto& ctx = this->acquire_right();
            if (mono_theatre) {
                // The scene panel is already complete. Submit black behind it
                // even if the UI copy was unavailable; never sample/clear its source.
                constexpr float black[]{0.0f, 0.0f, 0.0f, 1.0f};
                ctx.commands.clear_rtv(ctx, black, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                ctx.commands.execute();
                return;
            }
            //ctx.commands.copy(src, ctx.texture.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            // Copy the right half of the backbuffer to the right eye texture.
            D3D12_BOX src_box{};
            src_box.left = 0;
            src_box.top = 0;
            src_box.right = parent->m_backbuffer_size[0] / 2;
            src_box.bottom = parent->m_backbuffer_size[1];
            src_box.front = 0;
            src_box.back = 1;
            ctx.commands.copy_region(src, ctx.texture.Get(), &src_box, src_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            WindowMode::get()->draw_d3d12(ctx.commands.cmd_list.Get(), ctx.texture.Get(), ctx.get_rtv(),
                WindowMode::Layout::RIGHT_EYE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            ctx.commands.execute();
        }

        std::array<d3d12::TextureContext, 3> left_eye_tex{};
        std::array<d3d12::TextureContext, 3> right_eye_tex{};
        d3d12::TextureContext ui_tex{};
        uint32_t texture_counter{0};
        D3D12Component* parent{};

        friend class D3D12Component;
    } m_openvr;

    struct OpenXR {
        void initialize(XrSessionCreateInfo& session_info);
        std::optional<std::string> create_swapchains();
        void destroy_swapchains();
        // Stereo screen and mono theatre panels (WuWaPanelRelease.hpp). Call begin_panels before a frame's copies:
        // it hands over the pictures kept back from the last frame and decides how this frame's are handed over.
        void begin_panels(bool screen, bool mono, bool alternate, bool settling);
        void release_held_panels();
        void forget_panels(); // the view changed: what the panels hold belongs to the old one
        void copy(uint32_t swapchain_idx, ID3D12Resource* src,
            std::optional<std::function<void(d3d12::CommandContext&, ID3D12Resource*)>> pre_commands = std::nullopt,
            std::optional<std::function<void(d3d12::CommandContext&)>> additional_commands = std::nullopt,
            D3D12_RESOURCE_STATES src_state = D3D12_RESOURCE_STATE_PRESENT, D3D12_BOX* src_box = nullptr);

        void copy(uint32_t swapchain_idx, ID3D12Resource* src,
            D3D12_RESOURCE_STATES src_state = D3D12_RESOURCE_STATE_PRESENT, D3D12_BOX* src_box = nullptr)
        {
            this->copy(swapchain_idx, src, std::nullopt, std::nullopt, src_state, src_box);
        }
        void wait_for_all_copies() {
            std::scoped_lock _{this->mtx};

            for (auto& it : this->contexts) {
                for (auto& texture_ctx : it.second.texture_contexts) {
                    texture_ctx->commands.wait(INFINITE);
                }
            }
        }

        bool ever_acquired(uint32_t swapchain_idx) {
            std::scoped_lock _{this->mtx};

            auto it = this->contexts.find(swapchain_idx);
            if (it == this->contexts.end()) {
                return false;
            }

            return it->second.ever_acquired;
        }

        XrGraphicsBindingD3D12KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D12_KHR};

        struct SwapchainContext {
            std::vector<XrSwapchainImageD3D12KHR> textures{};
            std::vector<std::unique_ptr<d3d12::TextureContext>> texture_contexts{};
            DXGI_FORMAT window_rtv_format{DXGI_FORMAT_UNKNOWN};
            uint32_t num_textures_acquired{0};
            uint32_t failed_returns{0}; // frames in a row in which the runtime would not take an image back
            uint32_t last_acquired_texture{0};
            bool ever_acquired{false};
            std::optional<uint32_t> held_image{}; // drawn, not handed over yet (at most one)
            bool panel_shown{false};              // the runtime has a finished picture of the present view
        };

        std::unordered_map<uint32_t, SwapchainContext> contexts{};
        std::recursive_mutex mtx{};
        std::array<uint32_t, 2> last_resolution{};
        bool made_depth_with_null_defaults{false};
        uint64_t remade_ms{}; // when a refusing runtime last had its swapchains made again
        uint64_t retry_ms{};  // when to try again to make swapchains that could not be made; 0: all is well
        bool depth_asked{};   // the swapchains were made again for the depth picture since its option was turned on

        // Returns whether the runtime took the image.
        bool release_image(uint32_t swapchain_idx, SwapchainContext& ctx);
        // Gives back images an earlier frame could not hand over (WuWaPanelRelease.hpp). False: draw nothing this frame.
        bool give_back_images(uint32_t swapchain_idx, SwapchainContext& ctx);
        // Whether this swapchain exists and has its images.
        bool made(runtimes::OpenXR::SwapchainIndex index) const;
        bool depth_made(bool afr) const;
        // After create_swapchains: when to try again if it could not make what the headset needs.
        void plan_retry(bool afr);
        // Waits for a panel's GPU work, at most 100 ms: a late GPU costs one stale picture, not a hang.
        void finish_panel(d3d12::CommandContext& commands);

        wuwa_panel_release::When panel_release{wuwa_panel_release::When::AtOnce};
        bool panels_settling{false};
        uint64_t panels_drawn_ms{};
        bool queue_mismatch_logged{false};

        // Time spent waiting for the screens' pictures, logged every 300 panels.
        struct ScreenWait {
            uint32_t count{};
            uint32_t timeouts{};
            float total_ms{};
            float longest_ms{};

            void add(float ms, bool timed_out) {
                ++count;
                timeouts += timed_out;
                total_ms += ms;
                if (ms > longest_ms) longest_ms = ms; // windows.h defines max as a macro
            }
        } screen_wait{};

        friend class D3D12Component;
    } m_openxr;

    uint32_t m_backbuffer_size[2]{};

    uint32_t m_last_rendered_frame{0};
    bool m_force_reset{true};
    bool m_last_afr_state{false};
    int m_last_presentation_mode{-1};
    wuwa_memory_watch::Watch m_memory_watch{};
    Microsoft::WRL::ComPtr<IDXGIAdapter3> m_memory_adapter{};
    bool m_memory_adapter_tried{false};
    wuwa_view_curtain::Curtain m_curtain{}; // OpenXR: black while the game follows a switch of view
    bool m_mono_openvr_ready{false};
    bool m_submitted_left_eye{false};
    // OpenXR: the world was ready on the previous submitted frame (see on_frame).
    bool m_world_was_ready{false};
    uint64_t m_pair_pending_since{}; // WuWa: VR start, before the second eye's scene capture exists
    uint32_t m_pair_pending_frames{};
};
} // namespace vrmod
