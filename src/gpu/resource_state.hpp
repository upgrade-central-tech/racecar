#pragma once

#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_enums.hpp>
namespace racecar::gpu {

enum class ResourceType {
    Image,
    Buffer
};

struct ResourceState {
    ResourceType type;

    // unused for buffer types
    vk::ImageLayout layout;

    vk::AccessFlags2 access;
    vk::PipelineStageFlags2 pipeline_stages;
};

}