#include "execute.hpp"

#include "../gpu/create.hpp"
#include "../gpu/utility.hpp"
#include "../imgui/imgui.h"
#include "../imgui/imgui_impl_vulkan.h"
#include "compute_task.hpp"
#include "descriptor_set.hpp"
#include "draw_task.hpp"
#include "engine/gfx_task.hpp"
#include "engine/pipeline_barrier.hpp"
#include "gpu/buffer.hpp"
#include "gpu/resource_state.hpp"
#include "log.hpp"
#include "pipeline_barrier.hpp"
#include "state.hpp"
#include "task_list.hpp"

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_enums.hpp>

#include <cstddef>
#include <unordered_map>
#include <unordered_set>
#include <utility>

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

template <Task::Type TYPE>
void populate_desc_set_target_states(
    const std::vector<DescriptorSet*>& descriptor_sets,
    std::unordered_map<gpu::AllocatedBuffer*, gpu::ResourceState>& buffer_target_states,
    std::unordered_map<Image*, std::vector<gpu::ResourceState>>& image_mip_target_states
)
{
    static_assert( TYPE == Task::GFX || TYPE == Task::COMP );

    size_t frame_number = engine::State::GetConst( ).get_frame_index( );

    for ( DescriptorSet* desc_set : descriptor_sets ) {
        for ( DescriptorResourceEntry& entry :
              desc_set->descriptor_resource_tables[frame_number].entries ) {
            for ( size_t i = 0; i < entry.buffers.size( ); i++ ) {
                if ( entry.buffers[i] == nullptr ) {
                    // unbound, we should log this
                    continue;
                }

                vk::AccessFlags2 access_flags;
                vk::PipelineStageFlags2 pipeline_stage_flags;

                if constexpr ( TYPE == Task::GFX ) {
                    access_flags = gpu::get_vk_shader_access_flags( entry.access_state[i] );
                    pipeline_stage_flags = gpu::get_shader_pipeline_stages(
                        desc_set->shader_stage_flags & VK_SHADER_STAGE_ALL_GRAPHICS
                    );
                } else if constexpr ( TYPE == Task::COMP ) {
                    access_flags = gpu::get_vk_shader_access_flags( entry.access_state[i] );
                    pipeline_stage_flags = vk::PipelineStageFlagBits2::eComputeShader;
                }

                gpu::ResourceState& state = buffer_target_states[entry.buffers[i]];
                state.append( gpu::ResourceType::Buffer, access_flags, pipeline_stage_flags );
            }

            for ( size_t i = 0; i < entry.images.size( ); i++ ) {
                ImageData& img_data = entry.images[i];

                if ( img_data.image == nullptr ) {
                    // unbound, we should log this
                    continue;
                }

                vk::ImageLayout layout;
                vk::AccessFlags2 access_flags;
                vk::PipelineStageFlags2 pipeline_stage_flags;

                if constexpr ( TYPE == Task::GFX ) {
                    access_flags = gpu::get_vk_shader_access_flags( entry.access_state[i] );
                    pipeline_stage_flags = gpu::get_shader_pipeline_stages(
                        desc_set->shader_stage_flags & VK_SHADER_STAGE_ALL_GRAPHICS
                    );
                } else if constexpr ( TYPE == Task::COMP ) {
                    access_flags = gpu::get_vk_shader_access_flags( entry.access_state[i] );
                    pipeline_stage_flags = vk::PipelineStageFlagBits2::eComputeShader;
                }
                layout = static_cast<vk::ImageLayout>( img_data.layout );

                std::vector<gpu::ResourceState>&
                    mip_resource_states = image_mip_target_states[img_data.image];

                // first time requesting
                if ( mip_resource_states.empty( ) ) {
                    mip_resource_states.resize( img_data.image->mip_states.size( ) );
                }

                if ( img_data.range.baseMipLevel + img_data.range.levelCount >
                     mip_resource_states.size( ) ) {
                    log::error(
                        "[Descriptor Set Image Barrier] Image mip range [{}, {}) exceeds its {} "
                        "tracked mip states, skipping",
                        img_data.range.baseMipLevel,
                        img_data.range.baseMipLevel + img_data.range.levelCount,
                        mip_resource_states.size( )
                    );
                    continue;
                }

                for ( size_t mip = img_data.range.baseMipLevel;
                      mip < img_data.range.baseMipLevel + img_data.range.levelCount;
                      mip++ ) {
                    gpu::ResourceState& tgt_state = mip_resource_states[mip];
                    if ( layout != vk::ImageLayout::eUndefined ) {
                        if ( tgt_state.layout != vk::ImageLayout::eUndefined &&
                             tgt_state.layout != layout ) {
                            // error, trying to bind the image twice in two diff layouts
                            log::error(
                                "[Descriptor Set Image Barrier] Attempting to bind an image twice "
                                "in two different layouts"
                            );
                        }

                        tgt_state.layout = layout;
                    }
                    tgt_state
                        .append( gpu::ResourceType::Image, access_flags, pipeline_stage_flags );
                }
            }
        }
    }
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

            bool should_run = is_task_enabled( task );

            if ( should_run && task.type != Task::CPU_CALL && task.type != Task::GPU_CALL ) {
                // Brain-dead solution. We need to ensure the pointers advance
                if ( task.is_single_run && task.is_ran ) {
                    should_run = false;
                } else if ( task.predicate != nullptr && !task.predicate( ) ) {
                    should_run = false;
                }
            }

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
#elif 0
            // Current implementation only handles 1 pipeline barrier for a given task_ptr.
            // Builder design assumes that you can append several, but that's not handled.

            // Naive for loop search.
            int task_index = static_cast<int>( task_ptr );

            for ( auto& [barrier_index, barrier] : task_list.pipeline_barriers ) {
                if ( barrier_index == task_index ) {
                    run_pipeline_barrier( barrier, frame.render_cmdbuf );
                }
            }
#else
            // new pipeline barrier gen method
            // we will clean up this code later
            // i don't like this either

            PipelineBarrierDescriptor barrier;
            // set up label

            if ( should_run && task.type == Task::GFX ) {
                // desc sets
                GfxTask& gfx_task = task_list.gfx_tasks[gfx_ptr];

                std::unordered_map<gpu::AllocatedBuffer*, gpu::ResourceState> buffer_target_states;
                std::unordered_map<Image*, std::vector<gpu::ResourceState>> image_target_states;

                bool has_blend = false;
                bool has_depth_test = false;

                for ( DrawTask& draw_task : gfx_task.draw_tasks ) {
                    populate_desc_set_target_states<Task::Type::GFX>(
                        draw_task.descriptor_sets,
                        buffer_target_states,
                        image_target_states
                    );

                    gpu::AllocatedBuffer* index_buf = draw_task.draw_resource_descriptor
                                                          .index_buffer;
                    gpu::ResourceState& tgt_state = buffer_target_states[index_buf];
                    tgt_state.append(
                        gpu::ResourceType::Buffer,
                        vk::AccessFlagBits2::eIndexRead,
                        vk::PipelineStageFlagBits2::eIndexInput
                    );

                    for ( gpu::AllocatedBuffer* vertex_attrib_buf :
                          draw_task.draw_resource_descriptor.vertex_buffers ) {
                        gpu::ResourceState& tgt_state = buffer_target_states[vertex_attrib_buf];
                        tgt_state.append(
                            gpu::ResourceType::Buffer,
                            vk::AccessFlagBits2::eVertexAttributeRead,
                            vk::PipelineStageFlagBits2::eVertexAttributeInput
                        );
                    }

                    has_blend = has_blend || draw_task.pipeline.blend;
                    has_depth_test = has_depth_test || draw_task.pipeline.depth_test;
                }

                for ( Image* color_attachment : gfx_task.color_attachments ) {
                    if ( color_attachment->mip_states.empty( ) ) {
                        log::error(
                            "[Descriptor Set Image Barrier] Attempting to bind uninitialized image "
                            "as color attachment"
                        );
                        continue;
                    }

                    // color attachments can only be one mip, and rn its fixed to mip 0
                    std::vector<gpu::ResourceState>&
                        tgt_state = image_target_states[color_attachment];

                    if ( tgt_state.empty( ) ) {
                        tgt_state.resize( color_attachment->mip_states.size( ) );
                    } else {
                        // if someone has already set it
                        if ( tgt_state[0].layout != vk::ImageLayout::eUndefined ) {
                            log::error(
                                "[Descriptor Set Image Barrier] Attempting to bind an image as a "
                                "color attachment as well as in a descriptor set"
                            );
                        }
                    }

                    vk::AccessFlags2 tgt_access_flags = vk::AccessFlagBits2::eColorAttachmentWrite;
                    if ( has_blend || !gfx_task.clear_color ) {
                        tgt_access_flags |= vk::AccessFlagBits2::eColorAttachmentRead;
                    }

                    tgt_state[0].append(
                        gpu::ResourceType::Image,
                        tgt_access_flags,
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput
                    );
                    tgt_state[0].layout = vk::ImageLayout::eColorAttachmentOptimal;
                }

                Image* depth_attachment = gfx_task.depth_image;
                if ( depth_attachment == nullptr ) {

                } else if ( depth_attachment->mip_states.empty( ) ) {
                    log::error(
                        "[Descriptor Set Image Barrier] Attempting to bind uninitialized image "
                        "as depth attachment"
                    );
                } else {
                    std::vector<gpu::ResourceState>&
                        tgt_state = image_target_states[depth_attachment];

                    if ( tgt_state.empty( ) ) {
                        tgt_state.resize( depth_attachment->mip_states.size( ) );
                    } else {
                        // if someone has already set it
                        if ( tgt_state[0].layout != vk::ImageLayout::eUndefined ) {
                            log::error(
                                "[Descriptor Set Image Barrier] Attempting to bind an image as a "
                                "depth attachment as well as in a descriptor set"
                            );
                        }
                    }

                    vk::AccessFlags2
                        tgt_access_flags = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
                    if ( !gfx_task.clear_depth || has_depth_test ) {
                        tgt_access_flags |= vk::AccessFlagBits2::eDepthStencilAttachmentRead;
                    }

                    tgt_state[0].append(
                        gpu::ResourceType::Image,
                        tgt_access_flags,
                        vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                            vk::PipelineStageFlagBits2::eLateFragmentTests
                    );
                    tgt_state[0].layout = vk::ImageLayout::eDepthAttachmentOptimal;
                }

                append_buffer_barriers( &barrier, buffer_target_states );
                append_image_barriers( &barrier, image_target_states );
            } else if ( should_run && task.type == Task::COMP ) {
                ComputeTask& comp_task = task_list.cs_tasks[cs_ptr];

                std::unordered_map<gpu::AllocatedBuffer*, gpu::ResourceState> buffer_target_states;
                std::unordered_map<Image*, std::vector<gpu::ResourceState>> image_target_states;

                populate_desc_set_target_states<Task::Type::COMP>(
                    comp_task.descriptor_sets,
                    buffer_target_states,
                    image_target_states
                );

                append_buffer_barriers( &barrier, buffer_target_states );
                append_image_barriers( &barrier, image_target_states );
            } else if ( should_run && task.type == Task::BLIT ) {
                BlitTask& blit_task = task_list.blit_tasks[blit_ptr];

                std::unordered_map<Image*, std::vector<gpu::ResourceState>> image_target_states;

                auto add_blit_image = [&]( Image* image,
                                           vk::ImageLayout layout,
                                           vk::AccessFlags2 access ) {
                    if ( image == nullptr ) {
                        return;
                    }

                    if ( image->mip_states.empty( ) ) {
                        log::error(
                            "[Blit Image Barrier] Attempting to blit an uninitialized image"
                        );
                        return;
                    }

                    std::vector<gpu::ResourceState>& tgt_state = image_target_states[image];

                    if ( tgt_state.empty( ) ) {
                        tgt_state.resize( image->mip_states.size( ) );
                    } else if ( tgt_state[0].layout != vk::ImageLayout::eUndefined ) {
                        log::error( "[Blit Image Barrier] Attempting to blit an image to itself" );
                    }

                    tgt_state[0].append(
                        gpu::ResourceType::Image,
                        access,
                        vk::PipelineStageFlagBits2::eBlit
                    );
                    tgt_state[0].layout = layout;
                };

                add_blit_image(
                    blit_task.in_color,
                    vk::ImageLayout::eTransferSrcOptimal,
                    vk::AccessFlagBits2::eTransferRead
                );
                add_blit_image(
                    blit_task.out_color,
                    vk::ImageLayout::eTransferDstOptimal,
                    vk::AccessFlagBits2::eTransferWrite
                );

                append_image_barriers( &barrier, image_target_states );
            }

            if ( !barrier.buffer_barriers.empty( ) || !barrier.image_barriers.empty( ) ) {
                run_pipeline_barrier( barrier, frame.render_cmdbuf );
            }
#endif
            switch ( task.type ) {
            case Task::GFX: {
                GfxTask& gfx_task = task_list.gfx_tasks[gfx_ptr++];

                if ( !should_run ) {
                    break;
                }

                begin_task_label( frame.render_cmdbuf, task );
                execute_gfx_task( frame.render_cmdbuf, gfx_task );
                end_task_label( frame.render_cmdbuf );
                break;
            }

            case Task::COMP: {
                ComputeTask& cs_task = task_list.cs_tasks[cs_ptr++];

                if ( !should_run ) {
                    break;
                }

                begin_task_label( frame.render_cmdbuf, task );
                execute_cs_task( frame.render_cmdbuf, cs_task );
                end_task_label( frame.render_cmdbuf );
                break;
            }

            case Task::BLIT: {
                BlitTask& blit_task = task_list.blit_tasks[blit_ptr++];

                if ( !should_run ) {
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

                if ( !should_run ) {
                    break;
                }

                // This is not ran on the GPU! This is a purely CPU-side call.
                descriptor_task.task( );
                break;
            }

            case Task::GPU_CALL: {
                GPUTask& gpu_task = task_list.gpu_tasks[gpu_ptr++];

                if ( !should_run ) {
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
