#pragma once

#include "../gpu/vulkan_hpp.hpp"
#include "image.h"

#include <vector>
#include <unordered_map>

namespace racecar::engine {

struct BufferBarrier {
    /// The buffer to surround the barrier
    /// Non-owning. Must outlive the task list.
    const gpu::AllocatedBuffer* buffer = nullptr;

    /// the stage that the previous commands must reach
    vk::PipelineStageFlags2 src_stage;

    /// the data write type that must be available to stages after this
    vk::AccessFlags2 src_access;

    /// the stage at which the following commands must wait
    vk::PipelineStageFlags2 dst_stage;

    /// the data read type that the following commands will read it through
    vk::AccessFlags2 dst_access;

    VkBufferMemoryBarrier2 get_vk( ) const;
};

struct ImageBarrier {
    /// the stage that the previous commands must reach
    vk::PipelineStageFlags2 src_stage;

    /// the data write type that must be available to stages after this
    vk::AccessFlags2 src_access;

    /// the layout of the image in the previous stage
    vk::ImageLayout src_layout;

    /// the stage at which the following commands must wait
    vk::PipelineStageFlags2 dst_stage;

    /// the data read type that the following commands will read it through
    vk::AccessFlags2 dst_access;

    /// the layout of the image we want to transition to
    vk::ImageLayout dst_layout;

    /// Non-owning. Must outlive the task list.
    Image* image = nullptr;
    VkImageSubresourceRange range;

    VkImageMemoryBarrier2 get_vk( ) const;
};

struct PipelineBarrierDescriptor {
    std::vector<BufferBarrier> buffer_barriers;
    std::vector<ImageBarrier> image_barriers;
    std::string_view label;
};

void run_pipeline_barrier( const PipelineBarrierDescriptor& barrier, VkCommandBuffer cmd_buf );

/// Covers mip 0 only. For a mipped image use VK_IMAGE_SUBRESOURCE_RANGE_ALL_MIPS_COLOR instead.
/// this leaves levels 1..n in whatever layout they were already in.
constexpr VkImageSubresourceRange VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR = {
    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
    .baseMipLevel = 0,
    .levelCount = 1,
    .baseArrayLayer = 0,
    .layerCount = 1,
};

constexpr VkImageSubresourceRange VK_IMAGE_SUBRESOURCE_RANGE_ALL_MIPS_COLOR = {
    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
    .baseMipLevel = 0,
    .levelCount = VK_REMAINING_MIP_LEVELS,
    .baseArrayLayer = 0,
    .layerCount = 1,
};

constexpr VkImageSubresourceRange VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_DEPTH = {
    .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
    .baseMipLevel = 0,
    .levelCount = 1,
    .baseArrayLayer = 0,
    .layerCount = 1,
};

void append_buffer_barriers(
    PipelineBarrierDescriptor* pipeline_barrier,
    std::unordered_map<gpu::AllocatedBuffer*, gpu::ResourceState>& buffer_target_states
);

void append_image_barriers(
    PipelineBarrierDescriptor* barrier,
    std::unordered_map<Image*, std::vector<gpu::ResourceState>>& image_mip_target_states
);

}
