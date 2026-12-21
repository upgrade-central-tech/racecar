#include "state.hpp"

#include "../constants.hpp"
#include "../gpu/create.hpp"
#include "../log.hpp"

#include <algorithm>
#include <functional>

namespace racecar::engine {

namespace {

vkb::Swapchain create_swapchain( SDL_Window* window )
{
    const gpu::Common& vulkan = gpu::Common::GetConst( );
    VkSurfaceCapabilitiesKHR capabilities = { };

    gpu::check(
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
            vulkan.device.physical_device,
            vulkan.surface,
            &capabilities
        ),
        "vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed"
    );

    VkExtent2D swap_extent = std::invoke( [&]( ) -> VkExtent2D {
        if ( capabilities.currentExtent.width != std::numeric_limits<uint32_t>::max( ) ) {
            log::info(
                "[engine] Using current extent from vkGetPhysicalDeviceSurfaceCapabilitiesKHR"
            );
            return capabilities.currentExtent;
        }

        if ( int width = 0, height = 0; !SDL_GetWindowSizeInPixels( window, &width, &height ) ) {
            return {
                .width = std::clamp(
                    static_cast<uint32_t>( width ),
                    capabilities.minImageExtent.width,
                    capabilities.maxImageExtent.width
                ),
                .height = std::clamp(
                    static_cast<uint32_t>( height ),
                    capabilities.minImageExtent.height,
                    capabilities.maxImageExtent.height
                ),
            };
        } else {
            throw Exception( "[SDL] SDL_GetWindowSizeInPixels: {}", SDL_GetError( ) );
        }
    } );

    // This is VSync
    VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_RELAXED_KHR;

#if RACECAR_MACOS
    // On macOS there is no other way of disabling VSync; for NVIDIA on Windows, we have the NVIDIA
    // Control Panel to do that
    present_mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
#endif

    vkb::SwapchainBuilder swapchain_builder( vulkan.device );
    vkb::Result<vkb::Swapchain>
        swapchain_ret = swapchain_builder
                            .set_desired_extent( swap_extent.width, swap_extent.height )
                            .set_desired_min_image_count( capabilities.minImageCount )
                            .set_desired_present_mode( present_mode )
                            .set_desired_format(
                                { VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR }
                            )
                            .set_image_usage_flags(
                                VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                VK_IMAGE_USAGE_TRANSFER_DST_BIT
                            )
                            .build( );

    if ( !swapchain_ret ) {
        auto swapchain_error = static_cast<vkb::SwapchainError>( swapchain_ret.error( ).value( ) );
        throw Exception( "[vkb] Swapchain creation failed: {}", vkb::to_string( swapchain_error ) );
    }

    const vkb::Swapchain& swapchain = swapchain_ret.value( );

    if ( swapchain.image_format == VK_FORMAT_B8G8R8A8_SRGB ||
         swapchain.image_format == VK_FORMAT_R8G8B8A8_SRGB ) {
        log::warn(
            "[engine] Swapchain format {} is sRGB; the blit will encode a second "
            "(tonemapping.slang)",
            static_cast<int>( swapchain.image_format )
        );
    }

    log::info(
        "[engine] Initial swapchain extent: {}×{}",
        swapchain.extent.width,
        swapchain.extent.height
    );

    return swapchain;
}

void create_frame_data( )
{
    gpu::Common& vulkan = gpu::Common::GetMut( );
    engine::State& engine = engine::State::GetMut( );
    size_t num_images = engine.swapchain_images.size( );

    engine.frames = std::vector<FrameData>( num_images );
    engine.swapchain_semaphores = std::vector<SwapchainSemaphores>( num_images );
    engine.frame_overlap = static_cast<uint32_t>( num_images );
    engine.frame_number = 0;

    const VkCommandBufferAllocateInfo cmd_buf_info = gpu::create::command_buffer_allocate_info(
        engine.cmd_pool,
        1
    );
    const VkSemaphoreCreateInfo semaphore_info = gpu::create::semaphore_info( );
    const VkFenceCreateInfo fence_info = gpu::create::fence_info( VK_FENCE_CREATE_SIGNALED_BIT );

    for ( uint32_t i = 0; i < engine.frame_overlap; i++ ) {
        FrameData& frame = engine.frames[i];
        SwapchainSemaphores& swapchain_semaphores = engine.swapchain_semaphores[i];

        gpu::check(
            vkAllocateCommandBuffers( vulkan.device, &cmd_buf_info, &frame.start_cmdbuf ),
            "Failed to create start command buffer"
        );
        gpu::check(
            vkAllocateCommandBuffers( vulkan.device, &cmd_buf_info, &frame.render_cmdbuf ),
            "Failed to create render command buffer"
        );
        gpu::check(
            vkAllocateCommandBuffers( vulkan.device, &cmd_buf_info, &frame.end_cmdbuf ),
            "Failed to create end command buffer"
        );

        vulkan.destructor_stack.push_free_cmd_bufs(
            vulkan.device,
            engine.cmd_pool,
            { frame.start_cmdbuf, frame.render_cmdbuf, frame.end_cmdbuf }
        );

        gpu::check(
            vkCreateSemaphore( vulkan.device, &semaphore_info, nullptr, &frame.start_render_smp ),
            "Failed to create start render state semaphore"
        );
        vulkan.destructor_stack.push( vulkan.device, frame.start_render_smp, vkDestroySemaphore );

        gpu::check(
            vkCreateSemaphore( vulkan.device, &semaphore_info, nullptr, &frame.render_end_smp ),
            "Failed to create end render state semaphore"
        );
        vulkan.destructor_stack.push( vulkan.device, frame.render_end_smp, vkDestroySemaphore );

        gpu::check(
            vkCreateSemaphore( vulkan.device, &semaphore_info, nullptr, &frame.acquire_start_smp ),
            "Failed to create acquire start state semaphore"
        );
        vulkan.destructor_stack.push( vulkan.device, frame.acquire_start_smp, vkDestroySemaphore );

        gpu::check(
            vkCreateSemaphore(
                vulkan.device,
                &semaphore_info,
                nullptr,
                &swapchain_semaphores.end_present_smp
            ),
            "Failed to create end present state semaphore"
        );
        vulkan.destructor_stack
            .push( vulkan.device, swapchain_semaphores.end_present_smp, vkDestroySemaphore );

        gpu::check(
            vkCreateFence( vulkan.device, &fence_info, nullptr, &frame.render_fence ),
            "Failed to create render fence"
        );
        vulkan.destructor_stack.push( vulkan.device, frame.render_fence, vkDestroyFence );
    }

    log::info( "[engine] Created all frame data" );
}

} // namespace

size_t State::get_frame_index( ) const
{
    return static_cast<size_t>( frame_number % frame_overlap );
}

State& State::GetMut( )
{
    static State instance;
    return instance;
}

const State& State::GetConst( ) { return GetMut( ); }

void initialize( Context& ctx )
{
    gpu::Common& vulkan = gpu::Common::GetMut( );
    State& engine = State::GetMut( );

    try {
        engine.swapchain = create_swapchain( ctx.window );

        {
            vkb::Result<std::vector<VkImage>> images_res = engine.swapchain.get_images( );

            if ( !images_res ) {
                throw Exception(
                    "[vkb] Failed to get swapchain images: {}",
                    images_res.error( ).message( )
                );
            }

            engine.swapchain_images = std::move( images_res.value( ) );
        }

        {
            vkb::Result<std::vector<VkImageView>> image_views_res = engine.swapchain
                                                                        .get_image_views( );

            if ( !image_views_res ) {
                throw Exception(
                    "[vkb] Failed to get swapchain image views: {}",
                    image_views_res.error( ).message( )
                );
            }

            engine.swapchain_image_views = std::move( image_views_res.value( ) );
        }

        {
            VkCommandPoolCreateInfo graphics_cmd_pool_info = gpu::create::command_pool_info(
                vulkan.graphics_queue_family,
                VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT
            );

            gpu::check(
                vkCreateCommandPool(
                    vulkan.device,
                    &graphics_cmd_pool_info,
                    nullptr,
                    &engine.cmd_pool
                ),
                "Failed to create command pool"
            );

            vulkan.destructor_stack.push( vulkan.device, engine.cmd_pool, vkDestroyCommandPool );
        }

        create_frame_data( );

        float aspect = static_cast<float>( engine.swapchain.extent.width ) /
            static_cast<float>( engine.swapchain.extent.height );

        engine.camera = {
            .center = glm::vec3( 2.5f, 2.5f, 1.f ),
            .radius = 8.f,
            .azimuth = 0.f,
            .zenith = 0.f,
            .up = glm::vec3( 0.f, 1.f, 0.f ),
            .fov_y = float( glm::radians( 60.0 ) ),
            .aspect_ratio = aspect,
            .near_plane = 0.1f,
            .far_plane = 1000.f,
        };

        create_immediate_commands( engine.immediate_submit );
        create_immediate_sync_structures( engine.immediate_submit );
        create_descriptor_system( engine.frame_overlap, engine.descriptor_system );
    } catch ( const Exception& ex ) {
        log::error( "[engine] {}", ex.what( ) );
        throw Exception( "[engine] Failed to initialize" );
    }

    log::info( "[engine] Initialized!" );
}

void free( )
{
    State& engine = State::GetMut( );

    engine.swapchain.destroy_image_views( engine.swapchain_image_views );
    vkb::destroy_swapchain( engine.swapchain );
}

} // namespace racecar::engine
