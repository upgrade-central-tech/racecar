#include "volumetrics.hpp"

#include "atmosphere.hpp"
#include "camera_data.hpp"
#include "engine/descriptor_set.hpp"
#include "engine/draw_task.hpp"
#include "engine/gfx_task.hpp"
#include "engine/image.h"
#include "engine/pipeline.hpp"
#include "engine/pipeline_barrier.hpp"
#include "engine/state.hpp"
#include "engine/task_list.hpp"
#include "geometry/quad.hpp"
#include "gpu/common.hpp"
#include "gpu/create.hpp"
#include "gpu/utility.hpp"
#include "settings.h"

#include <glm/gtc/constants.hpp>
#include <vulkan/vulkan_core.h>

#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace racecar::volumetric {

constexpr std::string_view VOLUMETRIC_SHADER_MODULE_PATH = "../shaders/clouds/clouds.spv";
constexpr std::string_view
    VOLUMETRIC_COMPOSITE_SHADER_MODULE_PATH = "../shaders/clouds/cloud_composite.spv";
constexpr std::string_view
    VOLUMETRIC_RESOLVE_SHADER_MODULE_PATH = "../shaders/clouds/cloud_resolve.spv";

constexpr float CLOUD_NOISE_SCALE = 0.00005f;
constexpr float CLOUD_WIND_SPEED = 0.002f;
constexpr float CLOUD_RESET_CAMERA_DISTANCE = 10.f;
constexpr float CLOUD_RESET_FOV_FRACTION = 0.25f;
constexpr float CLOUD_RESET_SUN_ANGLE = glm::pi<float>( ) / 180.f;

Volumetric initialize( )
{
    const gpu::Common& vulkan = gpu::Common::GetConst( );
    const engine::State& engine = engine::State::GetConst( );
    Volumetric volumetric;
    geometry::quad::Mesh& scene_mesh = volumetric.scene_mesh;

    volumetric.full_res_march = std::make_unique<bool>( true );

    scene_mesh = geometry::quad::create( );

    if ( !generate_noise( volumetric ) ) {
        return { };
    }

    volumetric.uniform_buffer = create_uniform_buffer<ub_data::Clouds>(
        { },
        static_cast<size_t>( engine.frame_overlap )
    );

    // Initialize descriptor sets
    volumetric.uniform_desc_set = engine::generate_descriptor_set(
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER },
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT
    );

    volumetric.lut_desc_set = engine::generate_descriptor_set(
        {
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        },
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT
    );

    volumetric.sampler_desc_set = engine::generate_descriptor_set(
        { VK_DESCRIPTOR_TYPE_SAMPLER, VK_DESCRIPTOR_TYPE_SAMPLER },
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT
    );

    for ( engine::DescriptorSet& composite_desc_set : volumetric.texture_composite_desc_set ) {
        composite_desc_set = engine::generate_descriptor_set(
            { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE },
            VK_SHADER_STAGE_FRAGMENT_BIT
        );
    }

    engine::update_descriptor_set_uniform(
        volumetric.uniform_desc_set,
        volumetric.uniform_buffer,
        0
    );

    engine::update_descriptor_set_sampler(
        volumetric.sampler_desc_set,
        vulkan.global_samplers.linear_sampler,
        0
    );

    engine::update_descriptor_set_sampler(
        volumetric.sampler_desc_set,
        vulkan.global_samplers.linear_repeat_sampler,
        1
    );

    for ( engine::DescriptorSet& resolve_desc_set : volumetric.clouds_rotating_resolve_desc_set ) {
        resolve_desc_set = engine::generate_descriptor_set(
            {
                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                VK_DESCRIPTOR_TYPE_SAMPLER,
                VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
            },
            VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_VERTEX_BIT
        );
    }

    return volumetric;
}

bool generate_noise( [[maybe_unused]] Volumetric& volumetric )
{
    const engine::State& engine = engine::State::GetConst( );
    // Cumulus map generation
    {
        uint32_t cumulus_map_size = 256;

        volumetric.cumulus_map = engine::create_image(
            { cumulus_map_size, cumulus_map_size, 1 },
            VK_FORMAT_R8_UNORM,
            VK_IMAGE_TYPE_2D,
            VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT
        );

        engine::DescriptorSet cumulus_desc_set = engine::generate_descriptor_set(
            {
                VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            },
            VK_SHADER_STAGE_COMPUTE_BIT
        );

        engine::update_descriptor_set_image(
            cumulus_desc_set,
            volumetric.cumulus_map,
            VK_IMAGE_LAYOUT_GENERAL,
            2
        );

        VkShaderModule generate_cumulus_module = gpu::create::shader_module(
            "../shaders/clouds/cs_generate_cumulus.spv"
        );

        engine::Pipeline compute_pipeline = engine::create_compute_pipeline(
            { cumulus_desc_set.layouts[0] },
            generate_cumulus_module,
            "cs_generate_cumulus"
        );

        engine::immediate_submit( engine.immediate_submit, [&]( VkCommandBuffer command_buffer ) {
            gpu::utility::transition_image(
                command_buffer,
                volumetric.cumulus_map.vk_image,
                VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_GENERAL,
                VK_ACCESS_NONE,
                VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT
            );

            vkCmdBindPipeline(
                command_buffer,
                VK_PIPELINE_BIND_POINT_COMPUTE,
                compute_pipeline.handle
            );

            vkCmdBindDescriptorSets(
                command_buffer,
                VK_PIPELINE_BIND_POINT_COMPUTE,
                compute_pipeline.layout,
                0,
                1,
                cumulus_desc_set.descriptor_sets.data( ),
                0,
                nullptr
            );

            uint32_t x_groups = ( cumulus_map_size + 7 ) / 8;
            uint32_t y_groups = ( cumulus_map_size + 7 ) / 8;

            vkCmdDispatch( command_buffer, x_groups, y_groups, 1 );

            gpu::utility::transition_image(
                command_buffer,
                volumetric.cumulus_map.vk_image,
                VK_IMAGE_LAYOUT_GENERAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_SHADER_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT
            );
        } );

        engine::set_image_layout_state(
            volumetric.cumulus_map,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
        );
    }

    // Low frequency noise map generation
    {
        uint32_t low_freq_noise_size = 128;

        volumetric.low_freq_noise = engine::create_image(
            { low_freq_noise_size, low_freq_noise_size, low_freq_noise_size },
            VK_FORMAT_R8_UNORM,
            VK_IMAGE_TYPE_3D,
            VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT
        );

        engine::DescriptorSet low_freq_desc_set = engine::generate_descriptor_set(
            { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE },
            VK_SHADER_STAGE_COMPUTE_BIT
        );

        engine::update_descriptor_set_image(
            low_freq_desc_set,
            volumetric.low_freq_noise,
            VK_IMAGE_LAYOUT_GENERAL,
            0
        );

        VkShaderModule generate_low_freq_module = gpu::create::shader_module(
            "../shaders/clouds/cs_generate_low_frequency.spv"
        );

        engine::Pipeline compute_pipeline = engine::create_compute_pipeline(
            { low_freq_desc_set.layouts[0] },
            generate_low_freq_module,
            "cs_generate_low_frequency"
        );

        engine::immediate_submit( engine.immediate_submit, [&]( VkCommandBuffer command_buffer ) {
            gpu::utility::transition_image(
                command_buffer,
                volumetric.low_freq_noise.vk_image,
                VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_GENERAL,
                VK_ACCESS_NONE,
                VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT
            );

            vkCmdBindPipeline(
                command_buffer,
                VK_PIPELINE_BIND_POINT_COMPUTE,
                compute_pipeline.handle
            );

            vkCmdBindDescriptorSets(
                command_buffer,
                VK_PIPELINE_BIND_POINT_COMPUTE,
                compute_pipeline.layout,
                0,
                1,
                low_freq_desc_set.descriptor_sets.data( ),
                0,
                nullptr
            );

            uint32_t x_groups = ( low_freq_noise_size + 7 ) / 8;
            uint32_t y_groups = ( low_freq_noise_size + 7 ) / 8;
            uint32_t z_groups = ( low_freq_noise_size + 7 ) / 8;

            vkCmdDispatch( command_buffer, x_groups, y_groups, z_groups );

            gpu::utility::transition_image(
                command_buffer,
                volumetric.low_freq_noise.vk_image,
                VK_IMAGE_LAYOUT_GENERAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_SHADER_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT
            );
        } );

        engine::set_image_layout_state(
            volumetric.low_freq_noise,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
        );
    }

    // high frequency noise map generation
    {
        uint32_t high_freq_noise_size = 32;

        volumetric.high_freq_noise = engine::create_image(
            { high_freq_noise_size, high_freq_noise_size, high_freq_noise_size },
            VK_FORMAT_R8_UNORM,
            VK_IMAGE_TYPE_3D,
            VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT
        );

        engine::DescriptorSet high_freq_desc_set = engine::generate_descriptor_set(
            { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE },
            VK_SHADER_STAGE_COMPUTE_BIT
        );

        engine::update_descriptor_set_image(
            high_freq_desc_set,
            volumetric.high_freq_noise,
            VK_IMAGE_LAYOUT_GENERAL,
            1
        );

        VkShaderModule generate_high_freq_module = gpu::create::shader_module(
            "../shaders/clouds/cs_generate_high_frequency.spv"
        );

        engine::Pipeline compute_pipeline = engine::create_compute_pipeline(
            { high_freq_desc_set.layouts[0] },
            generate_high_freq_module,
            "cs_generate_high_frequency"
        );

        engine::immediate_submit( engine.immediate_submit, [&]( VkCommandBuffer command_buffer ) {
            gpu::utility::transition_image(
                command_buffer,
                volumetric.high_freq_noise.vk_image,
                VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_GENERAL,
                VK_ACCESS_NONE,
                VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT
            );

            vkCmdBindPipeline(
                command_buffer,
                VK_PIPELINE_BIND_POINT_COMPUTE,
                compute_pipeline.handle
            );

            vkCmdBindDescriptorSets(
                command_buffer,
                VK_PIPELINE_BIND_POINT_COMPUTE,
                compute_pipeline.layout,
                0,
                1,
                high_freq_desc_set.descriptor_sets.data( ),
                0,
                nullptr
            );

            uint32_t x_groups = ( high_freq_noise_size + 7 ) / 8;
            uint32_t y_groups = ( high_freq_noise_size + 7 ) / 8;
            uint32_t z_groups = ( high_freq_noise_size + 7 ) / 8;

            vkCmdDispatch( command_buffer, x_groups, y_groups, z_groups );

            gpu::utility::transition_image(
                command_buffer,
                volumetric.high_freq_noise.vk_image,
                VK_IMAGE_LAYOUT_GENERAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_SHADER_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT
            );
        } );

        engine::set_image_layout_state(
            volumetric.high_freq_noise,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
        );
    }

    return true;
}

void draw_volumetric(
    [[maybe_unused]] Volumetric& volumetric,
    [[maybe_unused]] engine::TaskList& task_list,
    engine::Image& color_attachment,
    engine::Image& irradiance_lut,
    engine::Image& transmittance_lut,
    UniformBuffer<ub_data::Camera>& camera_ubuffer
)
{
    const engine::State& engine = engine::State::GetConst( );
    // Build the low-res render image
    VkExtent2D color_dim = {
        color_attachment.image_extent.width,
        color_attachment.image_extent.height,
    };

    VkExtent2D low_res_dim = {
        color_dim.width >> 1, // Half resolution
        color_dim.height >> 1, // Half resolution
    };

    for ( engine::Image& cloud_buffer : volumetric.cloud_buffer ) {
        cloud_buffer = engine::create_image(
            {
                low_res_dim.width,
                low_res_dim.height,
                1,
            },
            color_attachment.image_format,
            VK_IMAGE_TYPE_2D,
            VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
        );

        engine::initialize_image_layout( cloud_buffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
    }

    for ( engine::Image& cloud_depth : volumetric.cloud_depth ) {
        cloud_depth = engine::create_image(
            {
                low_res_dim.width,
                low_res_dim.height,
                1,
            },
            VK_FORMAT_R16_SFLOAT,
            VK_IMAGE_TYPE_2D,
            VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
        );

        engine::initialize_image_layout( cloud_depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
    }

    volumetric.cloud_rotating_buffer = engine::create_image(
        {
            low_res_dim.width / 4,
            low_res_dim.height / 4,
            1,
        },
        color_attachment.image_format,
        VK_IMAGE_TYPE_2D,
        VK_SAMPLE_COUNT_1_BIT,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
    );

    volumetric.cloud_rotating_depth = engine::create_image(
        {
            low_res_dim.width / 4,
            low_res_dim.height / 4,
            1,
        },
        VK_FORMAT_R16_SFLOAT,
        VK_IMAGE_TYPE_2D,
        VK_SAMPLE_COUNT_1_BIT,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
    );

    engine::add_cpu_task(
        task_list,
        [&volumetric]( ) {
            std::swap( volumetric.cloud_buffer[0], volumetric.cloud_buffer[1] );
            std::swap( volumetric.cloud_depth[0], volumetric.cloud_depth[1] );
            std::swap(
                volumetric.clouds_rotating_resolve_desc_set[0],
                volumetric.clouds_rotating_resolve_desc_set[1]
            );
            std::swap(
                volumetric.texture_composite_desc_set[0],
                volumetric.texture_composite_desc_set[1]
            );
        },
        "Cloud Ping Pong"
    );

    // Transition the cloud write buffer and rotating buffer to color attachments
    engine::add_pipeline_barrier(
        task_list,
        engine::PipelineBarrierDescriptor {
            .buffer_barriers = { },
            .image_barriers =
                {
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eFragmentShader,
                        .src_access = vk::AccessFlagBits2::eNone,
                        .src_layout = vk::ImageLayout::eUndefined,
                        .dst_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        .dst_access = vk::AccessFlagBits2::eColorAttachmentRead |
                            vk::AccessFlagBits2::eColorAttachmentWrite,
                        .dst_layout = vk::ImageLayout::eColorAttachmentOptimal,
                        .image = &volumetric.cloud_buffer[0],
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eFragmentShader,
                        .src_access = vk::AccessFlagBits2::eNone,
                        .src_layout = vk::ImageLayout::eUndefined,
                        .dst_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        .dst_access = vk::AccessFlagBits2::eColorAttachmentRead |
                            vk::AccessFlagBits2::eColorAttachmentWrite,
                        .dst_layout = vk::ImageLayout::eColorAttachmentOptimal,
                        .image = &volumetric.cloud_depth[0],
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eFragmentShader,
                        .src_access = vk::AccessFlagBits2::eNone,
                        .src_layout = vk::ImageLayout::eUndefined,
                        .dst_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        .dst_access = vk::AccessFlagBits2::eColorAttachmentRead |
                            vk::AccessFlagBits2::eColorAttachmentWrite,
                        .dst_layout = vk::ImageLayout::eColorAttachmentOptimal,
                        .image = &volumetric.cloud_rotating_buffer,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eFragmentShader,
                        .src_access = vk::AccessFlagBits2::eNone,
                        .src_layout = vk::ImageLayout::eUndefined,
                        .dst_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        .dst_access = vk::AccessFlagBits2::eColorAttachmentRead |
                            vk::AccessFlagBits2::eColorAttachmentWrite,
                        .dst_layout = vk::ImageLayout::eColorAttachmentOptimal,
                        .image = &volumetric.cloud_rotating_depth,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                },
            .label = "Cloud Buffer to Attachment Pipeline Barrier",
        }
    );

    geometry::quad::Mesh& volumetric_mesh = volumetric.scene_mesh;

    // We ideally don't want to render this at full resolution. That would take too much time!
    engine::GfxTask volumetric_gfx_task = {
        .color_attachments = { &volumetric.cloud_buffer[0], &volumetric.cloud_depth[0] },
        .extent =
            {
                low_res_dim.width,
                low_res_dim.height,
            },
    };

    engine::Pipeline volumetric_pipeline;

    engine::update_descriptor_set_image(
        volumetric.lut_desc_set,
        volumetric.low_freq_noise,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        0
    );
    engine::update_descriptor_set_image(
        volumetric.lut_desc_set,
        volumetric.high_freq_noise,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        1
    );
    engine::update_descriptor_set_image(
        volumetric.lut_desc_set,
        volumetric.cumulus_map,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        2
    );
    engine::update_descriptor_set_image(
        volumetric.lut_desc_set,
        irradiance_lut,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        3
    );
    engine::update_descriptor_set_image(
        volumetric.lut_desc_set,
        transmittance_lut,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        4
    );

    // cloud rotating resolve desc set
    for ( size_t i = 0; i < 2; i++ ) {
        engine::DescriptorSet& resolve_desc_set = volumetric.clouds_rotating_resolve_desc_set[i];

        engine::update_descriptor_set_uniform( resolve_desc_set, camera_ubuffer, 0 );

        engine::update_descriptor_set_image(
            resolve_desc_set,
            volumetric.cloud_rotating_buffer,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            1
        );

        engine::update_descriptor_set_uniform( resolve_desc_set, volumetric.uniform_buffer, 2 );

        engine::update_descriptor_set_sampler(
            resolve_desc_set,
            gpu::Common::GetConst( ).global_samplers.linear_sampler,
            3
        );

        engine::update_descriptor_set_image(
            resolve_desc_set,
            volumetric.cloud_buffer[1 - i],
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            4
        );

        engine::update_descriptor_set_image(
            resolve_desc_set,
            volumetric.cloud_depth[1 - i],
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            5
        );

        engine::update_descriptor_set_image(
            resolve_desc_set,
            volumetric.cloud_rotating_depth,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            6
        );
    }

    try {
        volumetric_pipeline = engine::create_gfx_pipeline(
            engine::get_vertex_input_state_create_info( volumetric_mesh ),
            {
                volumetric.uniform_desc_set.layouts[0],
                volumetric.lut_desc_set.layouts[0],
                volumetric.sampler_desc_set.layouts[0],
            },
            {
                volumetric.cloud_buffer[0].image_format,
                volumetric.cloud_depth[0].image_format,
            },
            VK_SAMPLE_COUNT_1_BIT,
            false,
            true,
            gpu::create::shader_module( VOLUMETRIC_SHADER_MODULE_PATH ),
            engine::ShaderEntryPointStrings {
                .vertex_entry_name = engine::DEFAULT_VERTEX_ENTRY_NAME,
                .tess_control_entry_name = engine::DEFAULT_TESS_CONTROL_ENTRY_NAME,
                .tess_eval_entry_name = engine::DEFAULT_TESS_EVAL_ENTRY_NAME,
                .fragment_entry_name = "clouds_fullres",
            },
            false,
            false
        );
    } catch ( const Exception& ex ) {
        log::error( "Failed to create volumetrics graphics pipeline: {}", ex.what( ) );
        throw;
    }

    volumetric_gfx_task.draw_tasks.push_back( {
        .draw_resource_descriptor =
            {
                .vertex_buffers = { &volumetric_mesh.mesh_buffers.vertex_buffer },
                .index_buffer = &volumetric_mesh.mesh_buffers.index_buffer,
                .vertex_buffer_offsets = { 0 },
                .index_count = static_cast<uint32_t>( volumetric_mesh.indices.size( ) ),
            },
        .descriptor_sets =
            {
                &volumetric.uniform_desc_set,
                &volumetric.lut_desc_set,
                &volumetric.sampler_desc_set,
            },
        .pipeline = volumetric_pipeline,
    } );

    engine::add_gfx_task( task_list, volumetric_gfx_task, "Volumetric Clouds", [&]( ) {
        return *volumetric.full_res_march;
    } );

    volumetric.clouds_rotating_quarterres_pipeline = engine::create_gfx_pipeline(
        engine::get_vertex_input_state_create_info( geometry::quad::Mesh::get_instance( ) ),
        {
            volumetric.uniform_desc_set.layouts[0],
            volumetric.lut_desc_set.layouts[0],
            volumetric.sampler_desc_set.layouts[0],
        },
        {
            volumetric.cloud_rotating_buffer.image_format,
            volumetric.cloud_rotating_depth.image_format,
        },
        VK_SAMPLE_COUNT_1_BIT,
        false,
        true,
        gpu::create::shader_module( VOLUMETRIC_SHADER_MODULE_PATH ),
        engine::ShaderEntryPointStrings {
            .vertex_entry_name = engine::DEFAULT_VERTEX_ENTRY_NAME,
            .tess_control_entry_name = engine::DEFAULT_TESS_CONTROL_ENTRY_NAME,
            .tess_eval_entry_name = engine::DEFAULT_TESS_EVAL_ENTRY_NAME,
            .fragment_entry_name = "clouds_rotating_quarterres",
        },
        false,
        false
    );

    // Rotating quarterres pass
    engine::GfxTask rotating_clouds_gfx_task = {
        .clear_color = std::nullopt,
        .clear_depth = std::nullopt,
        .color_attachments =
            {
                &volumetric.cloud_rotating_buffer,
                &volumetric.cloud_rotating_depth,
            },
        .extent =
            {
                volumetric.cloud_rotating_buffer.image_extent.width,
                volumetric.cloud_rotating_buffer.image_extent.height,
            },
    };

    rotating_clouds_gfx_task.draw_tasks.push_back( {
        .draw_resource_descriptor =
            engine::DrawResourceDescriptor {
                .vertex_buffers =
                    { &geometry::quad::Mesh::get_instance( ).mesh_buffers.vertex_buffer },
                .index_buffer = &geometry::quad::Mesh::get_instance( )
                                    .mesh_buffers.index_buffer,
                .vertex_buffer_offsets = { 0 },
                .index_count = static_cast<uint32_t>(
                    geometry::quad::Mesh::get_instance( ).indices.size( )
                ),
            },
        .descriptor_sets =
            {
                &volumetric.uniform_desc_set,
                &volumetric.lut_desc_set,
                &volumetric.sampler_desc_set,
            },
        .pipeline = volumetric.clouds_rotating_quarterres_pipeline,
    } );

    engine::add_gfx_task( task_list, rotating_clouds_gfx_task, "Rotating Clouds March", [&]( ) {
        return !( *volumetric.full_res_march );
    } );

    engine::add_pipeline_barrier(
        task_list,
        engine::PipelineBarrierDescriptor {
            .buffer_barriers = { },
            .image_barriers =
                {
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        .src_access = vk::AccessFlagBits2::eColorAttachmentWrite,
                        .src_layout = vk::ImageLayout::eColorAttachmentOptimal,
                        .dst_stage = vk::PipelineStageFlagBits2::eFragmentShader,
                        .dst_access = vk::AccessFlagBits2::eShaderRead,
                        .dst_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                        .image = &volumetric.cloud_rotating_buffer,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        .src_access = vk::AccessFlagBits2::eColorAttachmentWrite,
                        .src_layout = vk::ImageLayout::eColorAttachmentOptimal,
                        .dst_stage = vk::PipelineStageFlagBits2::eFragmentShader,
                        .dst_access = vk::AccessFlagBits2::eShaderRead,
                        .dst_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                        .image = &volumetric.cloud_rotating_depth,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                },
            .label = "Rotating Cloud Buffer to Shader Read Pipeline Barrier",
        }
    );

    volumetric.clouds_rotating_resolve_pipeline = engine::create_gfx_pipeline(
        engine::get_vertex_input_state_create_info( geometry::quad::Mesh::get_instance( ) ),
        {
            volumetric.clouds_rotating_resolve_desc_set[0].layouts[0],
        },
        {
            volumetric.cloud_buffer[0].image_format,
            volumetric.cloud_depth[0].image_format,
        },
        VK_SAMPLE_COUNT_1_BIT,
        false,
        true,
        gpu::create::shader_module( VOLUMETRIC_RESOLVE_SHADER_MODULE_PATH ),
        engine::ShaderEntryPointStrings::defaults( ),
        false,
        false
    );

    // Rotating cloud resolve pass
    // This resource is temporal
    engine::GfxTask rotating_cloud_resolve_pass = {
        .clear_color = std::nullopt,
        .clear_depth = std::nullopt,
        .color_attachments = { &volumetric.cloud_buffer[0], &volumetric.cloud_depth[0] },
        .extent =
            {
                low_res_dim.width,
                low_res_dim.height,
            },
    };

    rotating_cloud_resolve_pass.draw_tasks.push_back( {
        .draw_resource_descriptor =
            engine::DrawResourceDescriptor {
                .vertex_buffers =
                    { &geometry::quad::Mesh::get_instance( ).mesh_buffers.vertex_buffer },
                .index_buffer = &geometry::quad::Mesh::get_instance( )
                                    .mesh_buffers.index_buffer,
                .vertex_buffer_offsets = { 0 },
                .index_count = static_cast<uint32_t>(
                    geometry::quad::Mesh::get_instance( ).indices.size( )
                ),
            },
        .descriptor_sets = { &volumetric.clouds_rotating_resolve_desc_set[0] },
        .pipeline = volumetric.clouds_rotating_resolve_pipeline,
    } );

    engine::add_gfx_task(
        task_list,
        rotating_cloud_resolve_pass,
        "Rotating Clouds Resolve",
        [&]( ) { return !( *volumetric.full_res_march ); }
    );

    // Transition the cloud_buffer to a read-only
    engine::add_pipeline_barrier(
        task_list,
        engine::PipelineBarrierDescriptor {
            .buffer_barriers = { },
            .image_barriers =
                {
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        .src_access = vk::AccessFlagBits2::eColorAttachmentWrite,
                        .src_layout = vk::ImageLayout::eColorAttachmentOptimal,
                        .dst_stage = vk::PipelineStageFlagBits2::eFragmentShader,
                        .dst_access = vk::AccessFlagBits2::eShaderRead,
                        .dst_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                        .image = &volumetric.cloud_buffer[0],
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        .src_access = vk::AccessFlagBits2::eColorAttachmentWrite,
                        .src_layout = vk::ImageLayout::eColorAttachmentOptimal,
                        .dst_stage = vk::PipelineStageFlagBits2::eFragmentShader,
                        .dst_access = vk::AccessFlagBits2::eShaderRead,
                        .dst_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                        .image = &volumetric.cloud_depth[0],
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                },
            .label = "Cloud Buffer to Shader Read Pipeline Barrier",
        }
    );

    // Prepare composite stage
    engine::GfxTask volumetric_composite_task = {
        .color_attachments = { &color_attachment },
        .extent = engine.swapchain.extent,
    };

    engine::Pipeline volumetric_composite_pipeline;
    try {
        volumetric_composite_pipeline = engine::create_gfx_pipeline(
            engine::get_vertex_input_state_create_info( volumetric_mesh ),
            {
                volumetric.uniform_desc_set.layouts[0],
                volumetric.texture_composite_desc_set[0].layouts[0],
                volumetric.sampler_desc_set.layouts[0],
            },
            {
                volumetric.cloud_buffer[0].image_format,
            },
            VK_SAMPLE_COUNT_1_BIT,
            true,
            true,
            gpu::create::shader_module( VOLUMETRIC_COMPOSITE_SHADER_MODULE_PATH ),
            engine::ShaderEntryPointStrings::defaults( ),
            false,
            false
        );
    } catch ( const Exception& ex ) {
        log::error( "Failed to create volumetrics graphics pipeline: {}", ex.what( ) );
        throw;
    }

    for ( size_t i = 0; i < 2; i++ ) {
        engine::update_descriptor_set_image(
            volumetric.texture_composite_desc_set[i],
            volumetric.cloud_buffer[i],
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            0
        );
    }

    volumetric_composite_task.draw_tasks.push_back( {
        .draw_resource_descriptor =
            {
                .vertex_buffers = { &volumetric_mesh.mesh_buffers.vertex_buffer },
                .index_buffer = &volumetric_mesh.mesh_buffers.index_buffer,
                .vertex_buffer_offsets = { 0 },
                .index_count = static_cast<uint32_t>( volumetric_mesh.indices.size( ) ),
            },
        .descriptor_sets =
            {
                &volumetric.uniform_desc_set,
                &volumetric.texture_composite_desc_set[0],
                &volumetric.sampler_desc_set,
            },
        .pipeline = volumetric_composite_pipeline,
    } );

    engine::add_gfx_task( task_list, volumetric_composite_task, "Cloud Composite" );
}

void update_volumetric_uniform_buffer(
    atmosphere::Atmosphere& atms, volumetric::Volumetric& volumetric, const CameraData& camera_data
)
{
    const engine::State& engine = engine::State::GetConst( );
    ub_data::Atmosphere atms_ub = atms.uniform_buffer.get_data( );

    ub_data::Clouds cloud_ub = volumetric.uniform_buffer.get_data( );

    // this is cheese. this will break if we ever start changing these values outside of this
    // function
    glm::vec3 prev_camera_position = cloud_ub.camera_position;
    glm::vec3 prev_forward = -glm::vec3( cloud_ub.inverse_view[2] );
    glm::vec3 prev_sun_direction = cloud_ub.sun_direction;

    cloud_ub.inverse_proj = glm::inverse( camera_data.projection );
    cloud_ub.inverse_view = glm::inverse( camera_data.view );
    cloud_ub.camera_position = camera::calculate_eye_position( engine.camera );
    float wind = static_cast<float>( engine.time ) * CLOUD_WIND_SPEED;
    glm::vec2 travel = engine.gamestate.world_position * CLOUD_NOISE_SCALE;

    bool has_prev_offset = engine.rendered_frames != 0;
    cloud_ub.prev_cloud_offset_x = has_prev_offset ? cloud_ub.cloud_offset_x : wind + travel.x;
    cloud_ub.prev_cloud_offset_y = has_prev_offset ? cloud_ub.cloud_offset_y : wind + travel.y;

    cloud_ub.cloud_offset_x = wind + travel.x;
    cloud_ub.sun_direction = glm::vec4( atms_ub.sun_direction, 1.0f );
    cloud_ub.cloud_offset_y = wind + travel.y;
    cloud_ub.cloud_params = glm::vec4(
        RuntimeSettings::Get<RacecarSettings::CLOUD_EXTINCTION>( ),
        RuntimeSettings::Get<RacecarSettings::CLOUD_EROSION>( ),
        atms_ub.radiance_exposure,
        0.0f
    );
    cloud_ub.rotating_pixel_index = static_cast<int>( engine.rendered_frames % 16 );

    volumetric.uniform_buffer.set_data( cloud_ub );
    volumetric.uniform_buffer.update( engine.get_frame_index( ) );

    // we need to expand this to flag a full res march when we teleport
    // or big camera change or whatever
    glm::vec3 forward = -glm::vec3( cloud_ub.inverse_view[2] );
    bool camera_teleported = glm::length( cloud_ub.camera_position - prev_camera_position ) >
        CLOUD_RESET_CAMERA_DISTANCE;
    bool camera_turned = glm::dot( prev_forward, forward ) <
        std::cos( CLOUD_RESET_FOV_FRACTION * engine.camera.fov_y );
    bool sun_moved = glm::dot(
                         glm::normalize( prev_sun_direction ),
                         glm::normalize( cloud_ub.sun_direction )
                     ) < std::cos( CLOUD_RESET_SUN_ANGLE );

    *volumetric.full_res_march = engine.rendered_frames < 1 || camera_teleported || camera_turned ||
        sun_moved;
}

}
