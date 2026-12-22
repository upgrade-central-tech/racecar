#include "pipeline_barrier.hpp"

#include "../log.hpp"
#include "gpu/resource_state.hpp"

#include <vulkan/vulkan_enums.hpp>

#include <algorithm>
#include <iterator>

namespace racecar::engine {

void run_pipeline_barrier( const PipelineBarrierDescriptor& barrier, VkCommandBuffer cmd_buf )
{
    std::vector<VkBufferMemoryBarrier2> vk_buffer_barriers;
    std::vector<VkImageMemoryBarrier2> vk_image_barriers;

    std::transform(
        barrier.buffer_barriers.begin( ),
        barrier.buffer_barriers.end( ),
        std::back_inserter( vk_buffer_barriers ),
        [=]( const BufferBarrier& b ) { return b.get_vk( ); }
    );

    std::transform(
        barrier.image_barriers.begin( ),
        barrier.image_barriers.end( ),
        std::back_inserter( vk_image_barriers ),
        [=]( const ImageBarrier& b ) { return b.get_vk( ); }
    );

    VkDependencyInfo info = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .pNext = VK_NULL_HANDLE,
        .dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT,
        .memoryBarrierCount = 0,
        .pMemoryBarriers = nullptr,
        .bufferMemoryBarrierCount = uint32_t( vk_buffer_barriers.size( ) ),
        .pBufferMemoryBarriers = vk_buffer_barriers.data( ),
        .imageMemoryBarrierCount = uint32_t( vk_image_barriers.size( ) ),
        .pImageMemoryBarriers = vk_image_barriers.data( ),
    };

#if RACECAR_DEBUG
    if ( !barrier.label.empty( ) ) {
        VkDebugUtilsLabelEXT label = {
            .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT,
            .pLabelName = barrier.label.data( ),
            .color = { 1, 0, 0, 1 },
        };
        vkCmdBeginDebugUtilsLabelEXT( cmd_buf, &label );
    }
#endif
    vkCmdPipelineBarrier2( cmd_buf, &info );
#if RACECAR_DEBUG
    if ( !barrier.label.empty( ) ) {
        vkCmdEndDebugUtilsLabelEXT( cmd_buf );
    }
#endif
}

VkBufferMemoryBarrier2 BufferBarrier::get_vk( ) const
{
    return VkBufferMemoryBarrier2 {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
        .pNext = VK_NULL_HANDLE,
        .srcStageMask = static_cast<VkPipelineStageFlags2>( src_stage ),
        .srcAccessMask = static_cast<VkAccessFlags2>( src_access ),
        .dstStageMask = static_cast<VkPipelineStageFlags2>( dst_stage ),
        .dstAccessMask = static_cast<VkAccessFlags2>( dst_access ),
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = buffer->handle,
        .offset = 0,
        .size = VK_WHOLE_SIZE,
    };
}

VkImageMemoryBarrier2 ImageBarrier::get_vk( ) const
{
    return VkImageMemoryBarrier2 {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .pNext = VK_NULL_HANDLE,
        .srcStageMask = static_cast<VkPipelineStageFlags2>( src_stage ),
        .srcAccessMask = static_cast<VkAccessFlags2>( src_access ),
        .dstStageMask = static_cast<VkPipelineStageFlags2>( dst_stage ),
        .dstAccessMask = static_cast<VkAccessFlags2>( dst_access ),
        .oldLayout = static_cast<VkImageLayout>( src_layout ),
        .newLayout = static_cast<VkImageLayout>( dst_layout ),
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image->vk_image,
        .subresourceRange = range,
    };
}

void append_buffer_barriers(
    PipelineBarrierDescriptor* barrier,
    std::unordered_map<gpu::AllocatedBuffer*, gpu::ResourceState>& buffer_target_states
)
{
    for ( auto& [buffer, tgt_state] : buffer_target_states ) {
        // set up barrier.label

        BufferBarrier buf_barrier;

        bool has_write = static_cast<bool>(
            ( buffer->resource_state.access | tgt_state.access ) &
            ( vk::AccessFlagBits2::eShaderWrite | vk::AccessFlagBits2::eShaderStorageWrite |
              vk::AccessFlagBits2::eTransferWrite )
        );

        // RAR
        if ( !has_write ) {
            // check if our tgt state is covered:
            bool covered_access = ( buffer->resource_state.access & tgt_state.access ) ==
                tgt_state.access;
            bool covered_pipeline_stages = ( buffer->resource_state.pipeline_stages &
                                             tgt_state.pipeline_stages ) ==
                tgt_state.pipeline_stages;

            if ( covered_access && covered_pipeline_stages ) {
                continue;
            }
        }

        buf_barrier = {
            .buffer = buffer,
            .src_stage = buffer->resource_state.pipeline_stages,
            .src_access = buffer->resource_state.access,
            .dst_stage = tgt_state.pipeline_stages,
            .dst_access = tgt_state.access,
        };

        barrier->buffer_barriers.push_back( buf_barrier );

        if ( !has_write ) {
            buffer->resource_state.access |= tgt_state.access;
            buffer->resource_state.pipeline_stages |= tgt_state.pipeline_stages;
        } else {
            buffer->resource_state.access = tgt_state.access;
            buffer->resource_state.pipeline_stages = tgt_state.pipeline_stages;
        }
    }
}

void append_image_barriers(
    PipelineBarrierDescriptor* barrier,
    std::unordered_map<Image*, std::vector<gpu::ResourceState>>& image_mip_target_states
)
{
    for ( auto& [image, mip_tgt_states] : image_mip_target_states ) {
        size_t mip_level = 0;
        while ( mip_level < mip_tgt_states.size( ) ) {
            size_t mip_count = 1;
            gpu::ResourceState& resource_state = image->mip_states[mip_level];
            gpu::ResourceState& tgt_state = mip_tgt_states[mip_level];

            if ( tgt_state.type == gpu::ResourceType::None ) {
                mip_level++;
                continue;
            }

            while ( mip_level + mip_count < mip_tgt_states.size( ) &&
                    tgt_state == mip_tgt_states[mip_level + mip_count] &&
                    image->mip_states[mip_level] == image->mip_states[mip_level + mip_count] ) {
                mip_count++;
            }

            // actual barrier creation
            ImageBarrier img_barrier;

            bool has_write = static_cast<bool>(
                                 ( resource_state.access | tgt_state.access ) &
                                 ( vk::AccessFlagBits2::eShaderWrite |
                                   vk::AccessFlagBits2::eShaderStorageWrite |
                                   vk::AccessFlagBits2::eTransferWrite |
                                   vk::AccessFlagBits2::eColorAttachmentWrite |
                                   vk::AccessFlagBits2::eDepthStencilAttachmentWrite )
                             ) ||
                ( resource_state.layout != tgt_state.layout &&
                  tgt_state.layout != vk::ImageLayout::eUndefined );

            // RAR
            if ( !has_write ) {
                // check if our tgt state is covered:
                bool covered_access = ( resource_state.access & tgt_state.access ) ==
                    tgt_state.access;
                bool covered_pipeline_stages = ( resource_state.pipeline_stages &
                                                 tgt_state.pipeline_stages ) ==
                    tgt_state.pipeline_stages;

                if ( covered_access && covered_pipeline_stages ) {
                    mip_level += mip_count;
                    continue;
                }
            }

            img_barrier = {
                .src_stage = resource_state.pipeline_stages,
                .src_access = resource_state.access,
                .src_layout = resource_state.layout,
                .dst_stage = tgt_state.pipeline_stages,
                .dst_access = tgt_state.access,
                .dst_layout = tgt_state.layout == vk::ImageLayout::eUndefined
                    ? resource_state.layout
                    : tgt_state.layout,
                .image = image,
                .range =
                    {
                        .aspectMask = static_cast<VkImageAspectFlags>(
                            image->image_format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                                        : VK_IMAGE_ASPECT_COLOR_BIT
                        ),
                        .baseMipLevel = static_cast<uint32_t>( mip_level ),
                        .levelCount = static_cast<uint32_t>( mip_count ),
                        .baseArrayLayer = 0,
                        .layerCount = 1,
                    },
            };

            if ( img_barrier.dst_layout == vk::ImageLayout::eUndefined ) {
                log::error(
                    "[Image Barrier] Image mips [{}, {}) are used without ever being written or "
                    "transitioned out of an undefined layout, skipping",
                    mip_level,
                    mip_level + mip_count
                );
                mip_level += mip_count;
                continue;
            }

            barrier->image_barriers.push_back( img_barrier );

            for ( size_t mip = mip_level; mip < mip_level + mip_count; mip++ ) {
                if ( !has_write ) {
                    image->mip_states[mip].access |= tgt_state.access;
                    image->mip_states[mip].pipeline_stages |= tgt_state.pipeline_stages;
                } else {
                    image->mip_states[mip].access = tgt_state.access;
                    image->mip_states[mip].pipeline_stages = tgt_state.pipeline_stages;
                }
                image->mip_states[mip].layout = img_barrier.dst_layout;
            }

            // end barrier creation

            mip_level += mip_count;
        }
    }
}

} // namespace racecar
