#include "descriptor_set.hpp"

#include "descriptors.hpp"
#include "gpu/buffer.hpp"
#include "gpu/resource_state.hpp"
#include "state.hpp"

#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_enums.hpp>

#include <algorithm>

namespace racecar::engine {

DescriptorSet generate_descriptor_set(
    const std::vector<VkDescriptorType>& types, VkShaderStageFlags shader_stage_flags
)
{
    engine::State& engine = engine::State::GetMut( );
    const size_t num_frames = engine.swapchain_images.size( );

    DescriptorSet desc_set = {
        .descriptor_sets = std::vector<VkDescriptorSet>( num_frames ),
        .layouts = std::vector<VkDescriptorSetLayout>( num_frames ),
        .shader_stage_flags = shader_stage_flags,
    };

    try {
        engine::DescriptorLayoutBuilder builder;

        desc_set.descriptor_resource_tables.resize( num_frames );
        for ( size_t i = 0; i < num_frames; ++i ) {
            desc_set.descriptor_resource_tables[i].entries.resize( types.size( ) );
        }

        for ( uint32_t i = 0; i < static_cast<uint32_t>( types.size( ) ); ++i ) {
            engine::descriptor_layout_builder::add_binding( builder, i, types[i] );

            for ( size_t f = 0; f < num_frames; ++f ) {
                gpu::ResourceType rt = gpu::get_descriptor_resource_type( types[i] );

                desc_set.descriptor_resource_tables[f].entries[i] = {
                    .resource_type = rt,
                    .access_state = { gpu::get_descriptor_resource_access_state( types[i] ) },
                    .images = std::vector<ImageData>(
                        rt == gpu::ResourceType::Image ? 1 : 0,
                        ImageData { }
                    ),
                    .buffers = std::vector<gpu::AllocatedBuffer*>(
                        rt == gpu::ResourceType::Buffer ? 1 : 0,
                        nullptr
                    ),
                };
            }
        }

        for ( size_t i = 0; i < num_frames; ++i ) {
            desc_set.layouts[i] = engine::descriptor_layout_builder::build(
                shader_stage_flags,
                builder
            );
            desc_set.descriptor_sets[i] = engine::descriptor_allocator::allocate(
                engine.descriptor_system.frame_allocators[i],
                desc_set.layouts[i]
            );
        }
    } catch ( const Exception& ex ) {
        log::error( "[DescriptorSet] Failed to generate" );
        throw;
    }

    return desc_set;
}

DescriptorSet generate_array_descriptor_set(
    const std::vector<VkDescriptorType>& types,
    VkShaderStageFlags shader_stage_flags,
    uint32_t count
)
{
    engine::State& engine = engine::State::GetMut( );
    const size_t num_frames = engine.swapchain_images.size( );

    DescriptorSet desc_set = {
        .descriptor_sets = std::vector<VkDescriptorSet>( num_frames ),
        .layouts = std::vector<VkDescriptorSetLayout>( num_frames ),
        .shader_stage_flags = shader_stage_flags,
    };

    try {
        engine::DescriptorLayoutBuilder builder;

        desc_set.descriptor_resource_tables.resize( num_frames );
        for ( size_t i = 0; i < num_frames; ++i ) {
            desc_set.descriptor_resource_tables[i].entries.resize( types.size( ) );
        }

        for ( uint32_t i = 0; i < static_cast<uint32_t>( types.size( ) ); ++i ) {
            engine::descriptor_layout_builder::add_array_binding( builder, i, types[i], count );

            for ( size_t f = 0; f < num_frames; ++f ) {
                gpu::ResourceType rt = gpu::get_descriptor_resource_type( types[i] );

                desc_set.descriptor_resource_tables[f].entries[i] = {
                    .resource_type = rt,
                    .access_state = std::vector<gpu::ResourceAccessState>(
                        count,
                        gpu::get_descriptor_resource_access_state( types[i] )
                    ),
                    .images = std::vector<ImageData>(
                        rt == gpu::ResourceType::Image ? count : 0,
                        { }
                    ),
                    .buffers = std::vector<gpu::AllocatedBuffer*>(
                        rt == gpu::ResourceType::Buffer ? count : 0,
                        nullptr
                    ),
                };
            }
        }

        for ( size_t i = 0; i < num_frames; ++i ) {
            desc_set.layouts[i] = engine::descriptor_layout_builder::build(
                shader_stage_flags,
                builder
            );
            desc_set.descriptor_sets[i] = engine::descriptor_allocator::allocate(
                engine.descriptor_system.frame_allocators[i],
                desc_set.layouts[i]
            );
        }
    } catch ( const Exception& ex ) {
        log::error( "[DescriptorSet] Failed to generate" );
        throw;
    }

    return desc_set;
}

void update_descriptor_set_image_array(
    DescriptorSet& desc_set,
    const std::vector<Image*>& imgs,
    VkImageLayout img_layout,
    int binding_idx,
    uint32_t array_count
)
{
    const gpu::Common& vulkan = gpu::Common::GetConst( );
    const engine::State& engine = engine::State::GetConst( );
    if ( imgs.empty( ) || array_count == 0 ) {
        return;
    }

    for ( size_t i = 0; i < engine.frame_overlap; ++i ) {
        std::vector<VkDescriptorImageInfo> image_infos;

        for ( uint32_t slot = 0; slot < array_count; slot++ ) {
            // Repeat the last entry across the unused tail. The shader never reads those slots,
            // but leaving descriptors unwritten is invalid.
            size_t img = std::min( size_t( slot ), imgs.size( ) - 1 );

            image_infos.push_back( {
                .sampler = VK_NULL_HANDLE,
                .imageView = imgs[img]->image_view,
                .imageLayout = img_layout,
            } );

            ImageData img_data = {
                .image = imgs[img],
                .range =
                    {
                        .aspectMask = static_cast<VkImageAspectFlags>(
                            imgs[img]->image_format == VK_FORMAT_D32_SFLOAT
                                ? VK_IMAGE_ASPECT_DEPTH_BIT
                                : VK_IMAGE_ASPECT_COLOR_BIT
                        ),
                        .baseMipLevel = 0,
                        .levelCount = static_cast<uint32_t>(
                            std::max<size_t>( 1, imgs[img]->mip_levels.size( ) )
                        ),
                        .baseArrayLayer = 0,
                        .layerCount = 1,
                    },
                .layout = img_layout,
            };

            desc_set.descriptor_resource_tables[i]
                .entries[static_cast<size_t>( binding_idx )]
                .images[slot] = img_data;
        }

        VkWriteDescriptorSet write_desc_set = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = desc_set.descriptor_sets[i],
            .dstBinding = static_cast<uint32_t>( binding_idx ),
            .descriptorCount = array_count,
            .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
            .pImageInfo = image_infos.data( ),
        };

        vkUpdateDescriptorSets( vulkan.device, 1, &write_desc_set, 0, nullptr );
    }
}

void update_descriptor_set_image(
    DescriptorSet& desc_set, Image& rw_img, VkImageLayout img_layout, int binding_idx
)
{
    const gpu::Common& vulkan = gpu::Common::GetConst( );
    const engine::State& engine = engine::State::GetConst( );
    for ( size_t i = 0; i < engine.frame_overlap; ++i ) {
        Image& alloc_image = rw_img;

        ImageData img_data = {
            .image = &alloc_image,
            .range =
                {
                    .aspectMask = static_cast<VkImageAspectFlags>(
                        alloc_image.image_format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                                         : VK_IMAGE_ASPECT_COLOR_BIT
                    ),
                    .baseMipLevel = 0,
                    .levelCount = static_cast<uint32_t>(
                        std::max<size_t>( 1, alloc_image.mip_levels.size( ) )
                    ),
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
            .layout = img_layout,
        };

        DescriptorResourceEntry& entry = desc_set.descriptor_resource_tables[i]
                                             .entries[static_cast<size_t>( binding_idx )];
        entry.images[0] = img_data;

        VkDescriptorImageInfo desc_image_info = {
            .sampler = VK_NULL_HANDLE,
            .imageView = alloc_image.image_view,
            .imageLayout = img_layout, // VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };

        VkWriteDescriptorSet write_desc_set = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = desc_set.descriptor_sets[i],
            .dstBinding = static_cast<uint32_t>( binding_idx ),
            .descriptorCount = 1,
            .descriptorType = ( entry.access_state[0] == gpu::READ_ONLY )
                ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .pImageInfo = &desc_image_info,
        };

        vkUpdateDescriptorSets( vulkan.device, 1, &write_desc_set, 0, nullptr );
    }
}

void update_descriptor_set_image_mip(
    DescriptorSet& desc_set, Image& rw_img, VkImageLayout img_layout, int binding_idx, size_t mip
)
{
    const gpu::Common& vulkan = gpu::Common::GetConst( );
    const engine::State& engine = engine::State::GetConst( );
    for ( size_t i = 0; i < engine.frame_overlap; ++i ) {
        Image& alloc_image = rw_img;

        ImageData img_data = {
            .image = &alloc_image,
            .range =
                {
                    .aspectMask = static_cast<VkImageAspectFlags>(
                        alloc_image.image_format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                                         : VK_IMAGE_ASPECT_COLOR_BIT
                    ),
                    .baseMipLevel = static_cast<uint32_t>( mip ),
                    .levelCount = 1,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
            .layout = img_layout,
        };

        DescriptorResourceEntry& entry = desc_set.descriptor_resource_tables[i]
                                             .entries[static_cast<size_t>( binding_idx )];
        entry.images[0] = img_data;

        VkDescriptorImageInfo desc_image_info = {
            .sampler = VK_NULL_HANDLE,
            .imageView = alloc_image.mip_levels[mip],
            .imageLayout = img_layout, // VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };

        VkWriteDescriptorSet write_desc_set = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = desc_set.descriptor_sets[i],
            .dstBinding = static_cast<uint32_t>( binding_idx ),
            .descriptorCount = 1,
            .descriptorType = ( entry.access_state[0] == gpu::READ_ONLY )
                ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .pImageInfo = &desc_image_info,
        };

        vkUpdateDescriptorSets( vulkan.device, 1, &write_desc_set, 0, nullptr );
    }
}

void update_descriptor_set_depth_image( DescriptorSet& desc_set, Image& depth_img, int binding_idx )
{
    const gpu::Common& vulkan = gpu::Common::GetConst( );
    const engine::State& engine = engine::State::GetConst( );
    for ( size_t i = 0; i < engine.frame_overlap; ++i ) {
        Image& img = depth_img;

        ImageData img_data = {
            .image = &img,
            .range =
                {
                    .aspectMask = static_cast<VkImageAspectFlags>( VK_IMAGE_ASPECT_DEPTH_BIT ),
                    .baseMipLevel = 0,
                    .levelCount = static_cast<uint32_t>(
                        std::max<size_t>( 1, img.mip_levels.size( ) )
                    ),
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
            .layout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
        };

        desc_set.descriptor_resource_tables[i]
            .entries[static_cast<size_t>( binding_idx )]
            .images[0] = img_data;

        VkDescriptorImageInfo desc_image_info = {
            .sampler = VK_NULL_HANDLE,
            .imageView = img.image_view,
            .imageLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
        };

        VkWriteDescriptorSet write_desc_set = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = desc_set.descriptor_sets[i],
            .dstBinding = static_cast<uint32_t>( binding_idx ),
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
            .pImageInfo = &desc_image_info,
        };

        vkUpdateDescriptorSets( vulkan.device, 1, &write_desc_set, 0, nullptr );
    }
}

void update_descriptor_set_sampler( DescriptorSet& desc_set, VkSampler sampler, int binding_idx )
{
    const gpu::Common& vulkan = gpu::Common::GetConst( );
    const engine::State& engine = engine::State::GetConst( );
    for ( size_t i = 0; i < engine.frame_overlap; ++i ) {
        VkDescriptorImageInfo desc_image_info = {
            .sampler = sampler,
            .imageView = VK_NULL_HANDLE,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };

        VkWriteDescriptorSet write_desc_set = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = desc_set.descriptor_sets[i],
            .dstBinding = static_cast<uint32_t>( binding_idx ),
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER,
            .pImageInfo = &desc_image_info,
        };

        vkUpdateDescriptorSets( vulkan.device, 1, &write_desc_set, 0, nullptr );
    }
}

#if RACECAR_RAY_TRACING
void update_descriptor_set_acceleration_structure(
    DescriptorSet& desc_set, VkAccelerationStructureKHR tlas, int binding_idx
)
{
    const gpu::Common& vulkan = gpu::Common::GetConst( );
    const engine::State& engine = engine::State::GetConst( );
    for ( size_t i = 0; i < engine.frame_overlap; ++i ) {
        VkWriteDescriptorSetAccelerationStructureKHR desc_as_info = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
            .pNext = VK_NULL_HANDLE,
            .accelerationStructureCount = 1,
            .pAccelerationStructures = &tlas,
        };

        VkWriteDescriptorSet write_desc_set = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .pNext = &desc_as_info, // IMPORTANT
            .dstSet = desc_set.descriptor_sets[i],
            .dstBinding = static_cast<uint32_t>( binding_idx ),
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
        };

        vkUpdateDescriptorSets( vulkan.device, 1, &write_desc_set, 0, nullptr );
    }
}

void update_descriptor_set_acceleration_structure_per_frame(
    DescriptorSet& desc_set, const std::vector<VkAccelerationStructureKHR>& tlases, int binding_idx
)
{
    const gpu::Common& vulkan = gpu::Common::GetConst( );
    const engine::State& engine = engine::State::GetConst( );

    if ( tlases.size( ) != engine.frame_overlap ) {
        throw Exception(
            "[Update Descriptor Set Acceleration Structure Per Frame] Expected one "
            "acceleration structure per frame in flight"
        );
    }

    for ( size_t i = 0; i < engine.frame_overlap; ++i ) {
        VkWriteDescriptorSetAccelerationStructureKHR desc_as_info = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
            .pNext = VK_NULL_HANDLE,
            .accelerationStructureCount = 1,
            .pAccelerationStructures = &tlases[i],
        };

        VkWriteDescriptorSet write_desc_set = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .pNext = &desc_as_info,
            .dstSet = desc_set.descriptor_sets[i],
            .dstBinding = static_cast<uint32_t>( binding_idx ),
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
        };

        vkUpdateDescriptorSets( vulkan.device, 1, &write_desc_set, 0, nullptr );
    }
}
#endif // RACECAR_RAY_TRACING

void update_descriptor_set_const_storage_buffer(
    DescriptorSet& desc_set, gpu::AllocatedBuffer& storage_buffer, int binding_idx
)
{
    const gpu::Common& vulkan = gpu::Common::GetConst( );
    const engine::State& engine = engine::State::GetConst( );
    VkBuffer buffer = storage_buffer.handle;

    for ( size_t i = 0; i < engine.frame_overlap; ++i ) {
        VkDescriptorBufferInfo buffer_info = {
            .buffer = buffer,
            .offset = 0,
            .range = VK_WHOLE_SIZE,
        };

        desc_set.descriptor_resource_tables[i]
            .entries[static_cast<size_t>( binding_idx )]
            .buffers[0] = &storage_buffer;

        VkWriteDescriptorSet write = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = desc_set.descriptor_sets[i],
            .dstBinding = static_cast<uint32_t>( binding_idx ),
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &buffer_info,
        };

        vkUpdateDescriptorSets( vulkan.device, 1, &write, 0, nullptr );
    }
}

} // namespace racecar::engine
