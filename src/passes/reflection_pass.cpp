#if RACECAR_RAY_TRACING

#include "reflection_pass.hpp"

#include "../engine/draw_task.hpp"
#include "../engine/pipeline_barrier.hpp"
#include "../geometry/quad.hpp"
#include "../gpu/create.hpp"
#include "reflection_mip_chain.hpp"

namespace racecar {

namespace {

constexpr std::string_view
    REFLECTION_PASS_SHADER_MODULE_PATH = "../shaders/reflections/reflections.spv";

}

void create_deferred_reflection_pipeline_barrier(
    engine::TaskList& task_list,
    deferred::GBuffers& gbuffers,
    engine::Image& reflection_color,
    engine::Image& reflection_data
)
{
    engine::add_pipeline_barrier(
        task_list,
        engine::PipelineBarrierDescriptor {
            .buffer_barriers = { },
            .image_barriers =
                {
                    deferred::color_write_to_frag_read( gbuffers.GBuffer_Position ),
                    deferred::color_write_to_frag_read( gbuffers.GBuffer_Velocity ),
                    deferred::color_write_to_frag_read( gbuffers.GBuffer_Normal ),
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eTopOfPipe,
                        .src_access = vk::AccessFlagBits2::eNone,
                        .src_layout = vk::ImageLayout::eUndefined,
                        .dst_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        .dst_access = vk::AccessFlagBits2::eColorAttachmentWrite,
                        .dst_layout = vk::ImageLayout::eColorAttachmentOptimal,
                        .image = &reflection_color,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eTopOfPipe,
                        .src_access = vk::AccessFlagBits2::eNone,
                        .src_layout = vk::ImageLayout::eUndefined,
                        .dst_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        .dst_access = vk::AccessFlagBits2::eColorAttachmentWrite,
                        .dst_layout = vk::ImageLayout::eColorAttachmentOptimal,
                        .image = &reflection_data,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                },
            .label = "Deferred Reflection Pipeline Barrier",
        }
    );
}

void create_reflection_pass_resources(
    ReflectionPassDescSets desc_sets,
    engine::Image* reflection_color,
    engine::Image* reflection_data,
    engine::Pipeline* reflection_pipeline,
    engine::DescriptorSet* reflection_buffer_desc_set,
    engine::GfxTask* reflection_gfx_task
)
{
    const engine::State& engine = engine::State::GetConst( );
    geometry::quad::Mesh& quad_mesh = geometry::quad::Mesh::get_instance( );

    *reflection_color = engine::create_image_mips(
        VkExtent3D( engine.swapchain.extent.width, engine.swapchain.extent.height, 1 ),
        VkFormat::VK_FORMAT_R16G16B16A16_SFLOAT,
        VkImageType::VK_IMAGE_TYPE_2D,
        VK_SAMPLE_COUNT_1_BIT,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
            VK_IMAGE_USAGE_STORAGE_BIT,
        ReflectionMipChain::MIP_COUNT
    );

    *reflection_data = engine::create_image_mips(
        VkExtent3D( engine.swapchain.extent.width, engine.swapchain.extent.height, 1 ),
        VkFormat::VK_FORMAT_R16G16B16A16_SFLOAT,
        VkImageType::VK_IMAGE_TYPE_2D,
        VK_SAMPLE_COUNT_1_BIT,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
            VK_IMAGE_USAGE_STORAGE_BIT,
        ReflectionMipChain::MIP_COUNT
    );

    *reflection_pipeline = engine::create_gfx_pipeline(
        engine::get_vertex_input_state_create_info( quad_mesh ),
        {
            desc_sets.uniform_desc_set.layouts[0],
            desc_sets.sampler_desc_set.layouts[0],
            desc_sets.gbuffer_desc_set.layouts[0],
            desc_sets.car_tlas_desc_set.layouts[0],
            desc_sets.car_desc_set.layouts[0],
            desc_sets.combined_textures_desc_set.layouts[0],
            desc_sets.terrain_shading_desc_set.layouts[0],
            desc_sets.sun_visibility_desc_set.layouts[0],
            desc_sets.gamestate_desc_set.layouts[0],
        },
        { VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT },
        VK_SAMPLE_COUNT_1_BIT,
        false,
        false,
        gpu::create::shader_module( REFLECTION_PASS_SHADER_MODULE_PATH ),
        engine::ShaderEntryPointStrings::defaults( ),
        false,
        false
    );

    engine::DrawResourceDescriptor reflection_prepass_desc {
        .vertex_buffers = { quad_mesh.mesh_buffers.vertex_buffer.handle },
        .index_buffer = quad_mesh.mesh_buffers.index_buffer.handle,
        .vertex_buffer_offsets = { 0 },
        .index_count = uint32_t( quad_mesh.indices.size( ) ),
    };

    engine::DrawTask reflection_prepass_task {
        .draw_resource_descriptor = reflection_prepass_desc,
        .descriptor_sets =
            {
                &desc_sets.uniform_desc_set,
                &desc_sets.sampler_desc_set,
                &desc_sets.gbuffer_desc_set,
                &desc_sets.car_tlas_desc_set,
                &desc_sets.car_desc_set,
                &desc_sets.combined_textures_desc_set,
                &desc_sets.terrain_shading_desc_set,
                &desc_sets.sun_visibility_desc_set,
                &desc_sets.gamestate_desc_set,
            },
        .pipeline = *reflection_pipeline,
    };

    *reflection_buffer_desc_set = engine::generate_descriptor_set(
        { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE },
        VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT
    );

    engine::update_descriptor_set_image(
        *reflection_buffer_desc_set,
        *reflection_color,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        0
    );

    engine::update_descriptor_set_image(
        *reflection_buffer_desc_set,
        *reflection_data,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        1
    );

    *reflection_gfx_task = {
        .clear_color = { { { 0.0f, 0.0f, 0.0f, 0.0f } } },
        .color_attachments = { reflection_color, reflection_data },
        .extent = engine.swapchain.extent,
    };

    reflection_gfx_task->draw_tasks.push_back( reflection_prepass_task );
}

}

#endif // RACECAR_RAY_TRACING
