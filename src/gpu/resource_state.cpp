#include "resource_state.hpp"
#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_enums.hpp>

namespace racecar::gpu {

ResourceType get_descriptor_resource_type( VkDescriptorType type )
{
    switch ( type ) {
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
    case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
    case VK_DESCRIPTOR_TYPE_SAMPLE_WEIGHT_IMAGE_QCOM:
    case VK_DESCRIPTOR_TYPE_BLOCK_MATCH_IMAGE_QCOM:
        return ResourceType::Image;

    case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
        return ResourceType::Buffer;

    case VK_DESCRIPTOR_TYPE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK:
    case VK_DESCRIPTOR_TYPE_MUTABLE_EXT:
    case VK_DESCRIPTOR_TYPE_MAX_ENUM:
    
    // for now, these are unsupported
    case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:
    case VK_DESCRIPTOR_TYPE_PARTITIONED_ACCELERATION_STRUCTURE_NV:
    case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_NV:
    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
        return ResourceType::None;
    }

    return ResourceType::None;
}

ResourceAccessState get_descriptor_resource_access_state( VkDescriptorType type )
{
    switch ( type ) {
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
    case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
    case VK_DESCRIPTOR_TYPE_MUTABLE_EXT:
        return READ_WRITE;

    case VK_DESCRIPTOR_TYPE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
    case VK_DESCRIPTOR_TYPE_SAMPLE_WEIGHT_IMAGE_QCOM:
    case VK_DESCRIPTOR_TYPE_BLOCK_MATCH_IMAGE_QCOM:
    case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
    case VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK:
    case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:
    case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_NV:
    case VK_DESCRIPTOR_TYPE_PARTITIONED_ACCELERATION_STRUCTURE_NV:
    case VK_DESCRIPTOR_TYPE_MAX_ENUM:
        return READ_ONLY;
    }

    return READ_ONLY;
}

vk::PipelineStageFlags2 get_shader_pipeline_stages( VkShaderStageFlags shader_stages )
{
    constexpr VkShaderStageFlags RAY_TRACING_STAGES = VK_SHADER_STAGE_RAYGEN_BIT_KHR |
        VK_SHADER_STAGE_ANY_HIT_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR |
        VK_SHADER_STAGE_MISS_BIT_KHR | VK_SHADER_STAGE_INTERSECTION_BIT_KHR |
        VK_SHADER_STAGE_CALLABLE_BIT_KHR;

    vk::PipelineStageFlags2 stages;

    if ( shader_stages & VK_SHADER_STAGE_VERTEX_BIT ) {
        stages |= vk::PipelineStageFlagBits2::eVertexShader;
    }
    if ( shader_stages & VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT ) {
        stages |= vk::PipelineStageFlagBits2::eTessellationControlShader;
    }
    if ( shader_stages & VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT ) {
        stages |= vk::PipelineStageFlagBits2::eTessellationEvaluationShader;
    }
    if ( shader_stages & VK_SHADER_STAGE_GEOMETRY_BIT ) {
        stages |= vk::PipelineStageFlagBits2::eGeometryShader;
    }
    if ( shader_stages & VK_SHADER_STAGE_FRAGMENT_BIT ) {
        stages |= vk::PipelineStageFlagBits2::eFragmentShader;
    }
    if ( shader_stages & VK_SHADER_STAGE_COMPUTE_BIT ) {
        stages |= vk::PipelineStageFlagBits2::eComputeShader;
    }
    if ( shader_stages & RAY_TRACING_STAGES ) {
        stages |= vk::PipelineStageFlagBits2::eRayTracingShaderKHR;
    }

    return stages;
}

vk::AccessFlags2 get_vk_shader_access_flags( ResourceAccessState access_state ) {
    switch (access_state) {
        case ResourceAccessState::READ_ONLY:
            return vk::AccessFlagBits2::eShaderRead;
        case ResourceAccessState::WRITE_ONLY:
            return vk::AccessFlagBits2::eShaderWrite;
        case racecar::gpu::ResourceAccessState::READ_WRITE:
            return vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderWrite;
    }

    // unreachable
    return vk::AccessFlagBits2::eNone;
}

void ResourceState::append(ResourceType type, vk::AccessFlags2 access_flags, vk::PipelineStageFlags2 pipeline_stage_flags) {
    this->type = type;
    this->pipeline_stages |= pipeline_stage_flags;
    this->access |= access_flags;
}

}
