#pragma once

#include <vulkan/vulkan_core.h>
namespace racecar::gpu {

enum class ResourceType {
    Image,
    Buffer
};

struct ResourceState {
    ResourceType type;

    // unused for buffer types
    VkImageLayout layout;
    
    VkAccessFlags2 access;
    VkPipelineStageFlags2 pipeline_stages;
};

}