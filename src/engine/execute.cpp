#include "execute.hpp"

#include "../imgui/imgui.h"
#include "../imgui/imgui_impl_vulkan.h"
#include "../gpu/create.hpp"
#include "../gpu/utility.hpp"
#include "task_list.hpp"

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

namespace racecar::engine {

namespace {

bool is_task_enabled( [[maybe_unused]] const Task& task )
{
#if RACECAR_DEV
    return task.is_enabled;
#else
    return true;
#endif
}

void begin_task_label( [[maybe_unused]] VkCommandBuffer cmd_buf, [[maybe_unused]] const Task& task )
{
#if RACECAR_DEBUG && RACECAR_DEV
    if ( vkCmdBeginDebugUtilsLabelEXT == nullptr ) {
        return;
    }

    VkDebugUtilsLabelEXT label = {
        .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT,
        .pLabelName = task.name.c_str( ),
        .color = { 0, 1, 0, 1 },
    };
    vkCmdBeginDebugUtilsLabelEXT( cmd_buf, &label );
#endif
}

void end_task_label( [[maybe_unused]] VkCommandBuffer cmd_buf )
{
#if RACECAR_DEBUG && RACECAR_DEV
    if ( vkCmdEndDebugUtilsLabelEXT == nullptr ) {
        return;
    }

    vkCmdEndDebugUtilsLabelEXT( cmd_buf );
#endif
}

} // namespace

void begin_frame( )
{
    const engine::State& engine = engine::State::GetConst( );
    const gpu::Common& vulkan = gpu::Common::GetConst( );

    const FrameData& frame = engine.frames[engine.get_frame_index( )];

    // Using the maximum 64-bit unsigned integer value effectively disables the timeout
    gpu::check(
        vkWaitForFences(
            vulkan.device,
            1,
            &frame.render_fence,
            VK_TRUE,
            std::numeric_limits<uint64_t>::max( )
        ),
        "Failed to wait for frame render fence"
    );

    // Manually reset previous frame's render fence to an unsignaled state
    gpu::check(
        vkResetFences( vulkan.device, 1, &frame.render_fence ),
        "Failed to reset frame render fence"
    );

    vkResetCommandBuffer( frame.start_cmdbuf, 0 );
    vkResetCommandBuffer( frame.render_cmdbuf, 0 );
    vkResetCommandBuffer( frame.end_cmdbuf, 0 );
}

void execute( TaskList& task_list, const gui::Gui& gui )
{
    engine::State& engine = engine::State::GetMut( );
    const gpu::Common& vulkan = gpu::Common::GetConst( );

    size_t frame_number = engine.get_frame_index( );
    FrameData& frame = engine.frames[frame_number];

    VkCommandBufferBeginInfo command_buffer_begin_info = gpu::create::command_buffer_begin_info(
        VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT
    );

    // Request swapchain index.
    uint32_t output_swapchain_index = 0;

    gpu::check(
        vkAcquireNextImageKHR(
            vulkan.device,
            engine.swapchain,
            std::numeric_limits<uint64_t>::max( ),
            frame.acquire_start_smp,
            nullptr,
            &output_swapchain_index
        ),
        "Failed to acquire next image from swapchain"
    );

    const VkImage& output_image = engine.swapchain_images[output_swapchain_index];
    const VkImageView& output_image_view = engine.swapchain_image_views[output_swapchain_index];

    SwapchainSemaphores& swapchain_semaphores = engine.swapchain_semaphores[output_swapchain_index];

    {
        // Make swapchain image writeable ( and clear! )
        vkBeginCommandBuffer( frame.start_cmdbuf, &command_buffer_begin_info );

        VkMemoryBarrier2 frame_memory_barrier = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
            .pNext = VK_NULL_HANDLE,
            .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
        };
        VkDependencyInfo frame_dependency_info = {
            .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
            .pNext = VK_NULL_HANDLE,
            .dependencyFlags = 0,
            .memoryBarrierCount = 1,
            .pMemoryBarriers = &frame_memory_barrier,
            .bufferMemoryBarrierCount = 0,
            .pBufferMemoryBarriers = nullptr,
            .imageMemoryBarrierCount = 0,
            .pImageMemoryBarriers = nullptr,
        };
        vkCmdPipelineBarrier2( frame.start_cmdbuf, &frame_dependency_info );

        gpu::utility::transition_image(
            frame.start_cmdbuf,
            output_image,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            0,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_NONE,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT
        );

        vkEndCommandBuffer( frame.start_cmdbuf );
    }

    gpu::create::AllSubmitInfo start_submit_info_all = gpu::create::all_submit_info( {
        .command_buffer = frame.start_cmdbuf,
        .wait_semaphore = frame.acquire_start_smp,
        .wait_flag_bits = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT,
        .signal_semaphore = frame.start_render_smp,
        .signal_flag_bits = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT,
    } );
    VkSubmitInfo2 start_submit_info = gpu::create::submit_info_from_all( start_submit_info_all );

    gpu::check(
        vkQueueSubmit2( vulkan.graphics_queue, 1, &start_submit_info, VK_NULL_HANDLE ),
        "Graphics queue submit failed"
    );

    {
        vkBeginCommandBuffer( frame.render_cmdbuf, &command_buffer_begin_info );

        size_t task_ptr = 0;
        size_t gfx_ptr = 0;
        size_t cs_ptr = 0;
        size_t blit_ptr = 0;
        size_t cpu_ptr = 0;
        size_t gpu_ptr = 0;
        for ( task_ptr = 0; task_ptr < task_list.tasks.size( ); task_ptr++ ) {
            Task& task = task_list.tasks[task_ptr];

#if 0
            // I'm leaving this chunk of code here in-case we want to loop back to its
            // ideas for refactoring later on. For now, the O(n) search work just fine as long
            // as we don't have a crazy amount of pipline barrieres per frame.
            auto search = std::find_if( task_list.pipeline_barriers.begin(),
                task_list.pipeline_barriers.end(),
                [=]( const std::pair<int, PipelineBarrierDescriptor>& v ) -> bool {
                    return v.first == int( task_ptr );
                } );

            if ( search != task_list.pipeline_barriers.end() ) {
                run_pipeline_barrier( ( *search ).second, frame.render_cmdbuf );
            }
#else
            // Current implementation only handles 1 pipeline barrier for a given task_ptr.
            // Builder design assumes that you can append several, but that's not handled.

            // Naive for loop search.
            int task_index = static_cast<int>( task_ptr );

            for ( auto& [barrier_index, barrier] : task_list.pipeline_barriers ) {
                if ( barrier_index == task_index ) {
                    run_pipeline_barrier( barrier, frame.render_cmdbuf );
                }
            }
#endif
            switch ( task.type ) {
            case Task::GFX: {
                GfxTask& gfx_task = task_list.gfx_tasks[gfx_ptr++];

                if ( !is_task_enabled( task ) ) {
                    break;
                }

                // Brain-dead solution. We need to ensure the pointers advance
                if ( task.is_single_run && task.is_ran ) {
                    break;
                }

                if ( task.predicate != nullptr && !task.predicate( ) ) {
                    break;
                }

                begin_task_label( frame.render_cmdbuf, task );
                execute_gfx_task( frame.render_cmdbuf, gfx_task );
                end_task_label( frame.render_cmdbuf );
                break;
            }

            case Task::COMP: {
                ComputeTask& cs_task = task_list.cs_tasks[cs_ptr++];

                if ( !is_task_enabled( task ) ) {
                    break;
                }

                // Brain-dead solution. We need to ensure the pointers advance
                if ( task.is_single_run && task.is_ran ) {
                    break;
                }

                if ( task.predicate != nullptr && !task.predicate( ) ) {
                    break;
                }

                begin_task_label( frame.render_cmdbuf, task );
                execute_cs_task( frame.render_cmdbuf, cs_task );
                end_task_label( frame.render_cmdbuf );
                break;
            }

            case Task::BLIT: {
                BlitTask& blit_task = task_list.blit_tasks[blit_ptr++];

                if ( !is_task_enabled( task ) ) {
                    break;
                }

                // Brain-dead solution. We need to ensure the pointers advance
                if ( task.is_single_run && task.is_ran ) {
                    break;
                }

                if ( task.predicate != nullptr && !task.predicate( ) ) {
                    break;
                }

                const VkImage& dst_image = ( blit_task.out_color != nullptr )
                    ? blit_task.out_color->vk_image
                    : output_image;

                begin_task_label( frame.render_cmdbuf, task );
                execute_blit_task( frame.render_cmdbuf, blit_task, dst_image );
                end_task_label( frame.render_cmdbuf );
                break;
            }

            case Task::CPU_CALL: {
                CPUTask& descriptor_task = task_list.cpu_tasks[cpu_ptr++];

                if ( !is_task_enabled( task ) ) {
                    break;
                }

                // This is not ran on the GPU! This is a purely CPU-side call.
                descriptor_task.task( );
                break;
            }

            case Task::GPU_CALL: {
                GPUTask& gpu_task = task_list.gpu_tasks[gpu_ptr++];

                if ( !is_task_enabled( task ) ) {
                    break;
                }

                begin_task_label( frame.render_cmdbuf, task );
                gpu_task.task( frame.render_cmdbuf );
                end_task_label( frame.render_cmdbuf );
                break;
            }

            default:
                throw Exception( "Unknown task type" );
            }

            if ( !task.is_ran ) {
                task.is_ran = true;
            }
        }

        // GUI render pass
        if ( gui.show_window ) {
            VkRenderingAttachmentInfo gui_color_attachment_info = {
                .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                .imageView = output_image_view,
                .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
                .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            };

            VkRenderingInfo gui_rendering_info = {
                .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                .renderArea = { .offset = { .x = 0, .y = 0 }, .extent = engine.swapchain.extent },
                .layerCount = 1,
                .colorAttachmentCount = 1,
                .pColorAttachments = &gui_color_attachment_info,
            };

            vkCmdBeginRendering( frame.render_cmdbuf, &gui_rendering_info );
            ImGui_ImplVulkan_RenderDrawData( ImGui::GetDrawData( ), frame.render_cmdbuf );
            vkCmdEndRendering( frame.render_cmdbuf );
        }

        vkEndCommandBuffer( frame.render_cmdbuf );
    }

    gpu::create::AllSubmitInfo render_submit_info_all = gpu::create::all_submit_info( {
        .command_buffer = frame.render_cmdbuf,
        .wait_semaphore = frame.start_render_smp,
        .wait_flag_bits = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT,
        .signal_semaphore = frame.render_end_smp,
        .signal_flag_bits = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT,
    } );
    VkSubmitInfo2 render_submit_info = gpu::create::submit_info_from_all( render_submit_info_all );

    gpu::check(
        vkQueueSubmit2( vulkan.graphics_queue, 1, &render_submit_info, VK_NULL_HANDLE ),
        "Graphics queue submit failed"
    );

    {
        vkBeginCommandBuffer( frame.end_cmdbuf, &command_buffer_begin_info );
        gpu::utility::transition_image(
            frame.end_cmdbuf,
            output_image,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            0,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT
        );
        vkEndCommandBuffer( frame.end_cmdbuf );
    }

    gpu::create::AllSubmitInfo end_submit_info_all = gpu::create::all_submit_info( {
        .command_buffer = frame.end_cmdbuf,
        .wait_semaphore = frame.render_end_smp,
        .wait_flag_bits = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT,
        .signal_semaphore = swapchain_semaphores.end_present_smp,
        .signal_flag_bits = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT,
    } );
    VkSubmitInfo2 end_submit_info = gpu::create::submit_info_from_all( end_submit_info_all );

    gpu::check(
        vkQueueSubmit2( vulkan.graphics_queue, 1, &end_submit_info, frame.render_fence ),
        "Graphics queue submit failed"
    );

    VkPresentInfoKHR present_info = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &swapchain_semaphores.end_present_smp,
        .swapchainCount = 1,
        .pSwapchains = &engine.swapchain.swapchain,
        .pImageIndices = &output_swapchain_index,
    };

    gpu::check(
        vkQueuePresentKHR( vulkan.graphics_queue, &present_info ),
        "Failed to present to screen"
    );
}

} // namespace racecar::engine
