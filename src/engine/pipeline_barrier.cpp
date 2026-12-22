#include "pipeline_barrier.hpp"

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

void append_buffer_barriers(PipelineBarrierDescriptor* barrier, std::unordered_map<gpu::AllocatedBuffer*, gpu::ResourceState>& buffer_target_states)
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

} // namespace racecar
