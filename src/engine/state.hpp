#pragma once

#include "../context.hpp"
#include "../orbit_camera.hpp"
#include "../gpu/buffer.hpp"
#include "descriptors.hpp"
#include "game/gamestate.h"
#include "imm_submit.hpp"

#include <SDL3/SDL.h>

namespace racecar::engine {

constexpr VkFormat DEPTH_FORMAT = VK_FORMAT_D32_SFLOAT;

struct FrameData {
    VkFence render_fence = VK_NULL_HANDLE;

    VkCommandBuffer start_cmdbuf = VK_NULL_HANDLE;
    VkCommandBuffer render_cmdbuf = VK_NULL_HANDLE;
    VkCommandBuffer end_cmdbuf = VK_NULL_HANDLE;

    VkSemaphore acquire_start_smp = VK_NULL_HANDLE;
    VkSemaphore start_render_smp = VK_NULL_HANDLE;
    VkSemaphore render_end_smp = VK_NULL_HANDLE;
};

struct SwapchainSemaphores {
    VkSemaphore end_present_smp = VK_NULL_HANDLE;
};

/// Global engine state.
struct State {
    vkb::Swapchain swapchain;
    std::vector<VkImage> swapchain_images;
    std::vector<VkImageView> swapchain_image_views;

    float screen_width;
    float screen_height;

    camera::OrbitCamera camera;

    uint32_t frame_overlap = 1;
    uint32_t frame_number = 1;
    uint32_t rendered_frames = 0;

    ImmediateSubmit immediate_submit = { };

    VkCommandPool cmd_pool = VK_NULL_HANDLE;

    std::vector<FrameData> frames;
    std::vector<SwapchainSemaphores> swapchain_semaphores;

    DescriptorSystem descriptor_system = { };

    size_t get_frame_index( ) const;

#if RACECAR_RAY_TRACING
    std::vector<gpu::rt::AccelerationStructure> blas;

    // TLAS is a per-frame resource
    std::vector<gpu::rt::AccelerationStructure> tlas;
#endif // RACECAR_RAY_TRACING

    double time = 0.f; ///< Expressed in seconds.
    double delta = 0.f; ///< Expressed in seconds.

    GameState gamestate;

    static State& GetMut( );
    static const State& GetConst( );
};

void initialize( Context& ctx );
void free( );

} // namespace racecar::engine
