#pragma once

#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_enums.hpp>

namespace racecar::gpu {

enum class ResourceType {
    None,
    Image,
    Buffer
};

// this is really only relevant for rwimages but we're gonna globalize it anyways
enum ResourceAccessState {
    READ_ONLY,
    WRITE_ONLY,
    READ_WRITE
};

struct ResourceState {
    ResourceType type;

    // unused for buffer types
    vk::ImageLayout layout;

    vk::AccessFlags2 access;
    vk::PipelineStageFlags2 pipeline_stages;
};

// helper function
ResourceType get_descriptor_resource_type(VkDescriptorType type);

// helper, but not exact e.g. RWTextures
ResourceAccessState get_descriptor_resource_access_state(VkDescriptorType type);

}
