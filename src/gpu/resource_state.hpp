#pragma once

#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_enums.hpp>

namespace racecar::gpu {

enum class ResourceType { None, Image, Buffer };

// this is really only relevant for rwimages but we're gonna globalize it anyways
enum ResourceAccessState { READ_ONLY, WRITE_ONLY, READ_WRITE };

struct ResourceState {
    ResourceType type = ResourceType::None;

    // unused for buffer types
    vk::ImageLayout layout = vk::ImageLayout::eUndefined;

    vk::AccessFlags2 access;
    vk::PipelineStageFlags2 pipeline_stages;

    void append(
        ResourceType type,
        vk::AccessFlags2 access_flags,
        vk::PipelineStageFlags2 pipeline_stage_flags
    );

    bool operator==( const ResourceState& ) const = default;
};

// helper function
ResourceType get_descriptor_resource_type( VkDescriptorType type );

// helper, but not exact e.g. RWTextures
ResourceAccessState get_descriptor_resource_access_state( VkDescriptorType type );

vk::PipelineStageFlags2 get_shader_pipeline_stages( VkShaderStageFlags shader_stages );

vk::AccessFlags2 get_vk_shader_access_flags( ResourceAccessState access_state );

}
