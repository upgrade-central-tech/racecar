#include "lighting_pass.hpp"

#include "../engine/draw_task.hpp"
#include "../engine/gfx_task.hpp"
#include "../engine/pipeline_barrier.hpp"
#include "../geometry/quad.hpp"
#include "../gpu/create.hpp"

namespace racecar {

namespace {

constexpr std::string_view LIGHTING_PASS_SHADER_MODULE_PATH = "../shaders/deferred/lighting.spv";

}

void create_deferred_lighting_pipeline_barrier(
    engine::TaskList& task_list, deferred::GBuffers& gbuffers, engine::Image& screen_color
)
{
    engine::add_pipeline_barrier(
        task_list,
        engine::PipelineBarrierDescriptor {
            .buffer_barriers = { },
            .image_barriers =
                {
#if !RACECAR_RAY_TRACING
                    deferred::color_write_to_frag_read( gbuffers.GBuffer_Position ),
                    deferred::color_write_to_frag_read( gbuffers.GBuffer_Velocity ),
                    deferred::color_write_to_frag_read( gbuffers.GBuffer_Normal ),
#endif // RACECAR_RAY_TRACING
                    deferred::color_write_to_frag_read( gbuffers.GBuffer_Tangent ),
                    deferred::color_write_to_frag_read( gbuffers.GBuffer_UV ),
                    deferred::color_write_to_frag_read( gbuffers.GBuffer_Albedo ),
                    deferred::color_write_to_frag_read( gbuffers.GBuffer_Packed_Data ),
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                            vk::PipelineStageFlagBits2::eLateFragmentTests,
                        .src_access = vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                        .src_layout = vk::ImageLayout::eDepthAttachmentOptimal,
                        .dst_stage = vk::PipelineStageFlagBits2::eFragmentShader,
                        .dst_access = vk::AccessFlagBits2::eShaderRead,
                        .dst_layout = vk::ImageLayout::eDepthReadOnlyOptimal,
                        .image = &gbuffers.GBuffer_Depth,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_DEPTH,
                    },
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                            vk::PipelineStageFlagBits2::eLateFragmentTests,
                        .src_access = vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                        .src_layout = vk::ImageLayout::eDepthAttachmentOptimal,
                        .dst_stage = vk::PipelineStageFlagBits2::eFragmentShader,
                        .dst_access = vk::AccessFlagBits2::eShaderRead,
                        .dst_layout = vk::ImageLayout::eDepthReadOnlyOptimal,
                        .image = &gbuffers.GBuffer_DepthMS,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_DEPTH,
                    },
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        .src_access = vk::AccessFlagBits2::eColorAttachmentWrite,
                        .src_layout = vk::ImageLayout::eColorAttachmentOptimal,
                        .dst_stage = vk::PipelineStageFlagBits2::eComputeShader,
                        .dst_access = vk::AccessFlagBits2::eShaderWrite,
                        .dst_layout = vk::ImageLayout::eGeneral,
                        .image = &screen_color,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                },
            .label = "GBuffer to Deferred Lighting Pipeline Barrier",
        }
    );
}

void create_terrain_car_screen_pipeline_barrier(
    engine::TaskList& task_list, engine::Image& screen_color
)
{
    engine::add_pipeline_barrier(
        task_list,
        engine::PipelineBarrierDescriptor {
            .buffer_barriers = { },
            .image_barriers =
                {
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eComputeShader,
                        .src_access = vk::AccessFlagBits2::eShaderStorageWrite,
                        .src_layout = vk::ImageLayout::eGeneral,
                        .dst_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        .dst_access = vk::AccessFlagBits2::eColorAttachmentRead |
                            vk::AccessFlagBits2::eColorAttachmentWrite,
                        .dst_layout = vk::ImageLayout::eColorAttachmentOptimal,
                        .image = &screen_color,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                },
            .label = "Terrain to Car Lighting Pipeline Barrier",
        }
    );
}

void create_lighting_pass_resources(
    LightingPassDescSets desc_sets, engine::Pipeline* lighting_pass_pipeline
)
{
    *lighting_pass_pipeline = engine::create_gfx_pipeline(
        engine::get_vertex_input_state_create_info( geometry::quad::Mesh::get_instance( ) ),
        {
            desc_sets.uniform_desc_set.layouts[0],
            desc_sets.material_desc_sets[0].layouts[0],
            desc_sets.lut_sets.layouts[0],
            desc_sets.sampler_desc_set.layouts[0],
            desc_sets.gbuffer_desc_set.layouts[0],
#if RACECAR_RAY_TRACING
            desc_sets.car_tlas_desc_set.layouts[0],
            desc_sets.reflection_buffer_desc_set.layouts[0],
#endif // RACECAR_RAY_TRACING
            desc_sets.sun_visibility_desc_set.layouts[0],
            desc_sets.ao_read_desc_set.layouts[0],
        },
        { VK_FORMAT_R16G16B16A16_SFLOAT },
        VK_SAMPLE_COUNT_1_BIT,
        true,
        false,
        gpu::create::shader_module( LIGHTING_PASS_SHADER_MODULE_PATH ),
        engine::ShaderEntryPointStrings::defaults( ),
        false,
        false
    );
}

void car_lighting_pass(
    LightingPassDescSets desc_sets,
    engine::Pipeline& lighting_pass_pipeline,
    engine::Image& screen_color,
    engine::TaskList& task_list
)
{
    const engine::State& engine = engine::State::GetConst( );
    geometry::quad::Mesh& quad_mesh = geometry::quad::Mesh::get_instance( );

    engine::GfxTask lighting_pass_gfx_task = {
        .clear_depth = 1.0f,
        .color_attachments = { &screen_color },
        .extent = engine.swapchain.extent,
    };

    lighting_pass_gfx_task.draw_tasks.push_back( {
        .draw_resource_descriptor =
            {
                .vertex_buffers = { quad_mesh.mesh_buffers.vertex_buffer.handle },
                .index_buffer = quad_mesh.mesh_buffers.index_buffer.handle,
                .vertex_buffer_offsets = { 0 },
                .index_count = static_cast<uint32_t>( quad_mesh.indices.size( ) ),
            },
        .descriptor_sets =
            {
                &desc_sets.uniform_desc_set,
                &desc_sets.material_desc_sets[static_cast<size_t>( 0 )], // THIS IS WRONG; NEEDS FIX
                &desc_sets.lut_sets,
                &desc_sets.sampler_desc_set,
                &desc_sets.gbuffer_desc_set,
#if RACECAR_RAY_TRACING
                &desc_sets.car_tlas_desc_set,
                &desc_sets.reflection_buffer_desc_set,
#endif // RACECAR_RAY_TRACING
                &desc_sets.sun_visibility_desc_set,
                &desc_sets.ao_read_desc_set,
            },
        .pipeline = lighting_pass_pipeline,
    } );

    engine::add_gfx_task( task_list, lighting_pass_gfx_task, "Lighting" );
}

}
