#include "post_processing.hpp"

#include "../engine/pipeline_barrier.hpp"
#include "engine/blit_task.hpp"
#include "engine/task_list.hpp"

#include <vulkan/vulkan_core.h>

namespace racecar {

// Convert the screen_color/rendered image to read-only.
// Output screen buffer must be converted to write-only.
// These are special pipeline barriers, since it is assumed that
// the scene color was rendered to via gfx draw calls, hence the attachment.
// We may need future helpers to convert from attachment to cs write, etc. and vice versa.
//
// Current limitation assumes that all post-processing calls are done via compute shader
// hence the VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT stage.
void create_screen_buffer_pipeline_barrier(
    engine::Image& screen_color, engine::Image& screen_buffer, engine::TaskList& task_list
)
{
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
                        .dst_stage = vk::PipelineStageFlagBits2::eComputeShader,
                        .dst_access = vk::AccessFlagBits2::eShaderRead,
                        .dst_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                        .image = &screen_color,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        .src_access = vk::AccessFlagBits2::eNone,
                        .src_layout = vk::ImageLayout::eUndefined,
                        .dst_stage = vk::PipelineStageFlagBits2::eComputeShader,
                        .dst_access = vk::AccessFlagBits2::eShaderWrite,
                        .dst_layout = vk::ImageLayout::eGeneral,
                        .image = &screen_buffer,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                },
            .label = "Scene Color to Post Processing Pipeline Barrier",
        }
    );
}

void create_screen_buffer_present_pipeline_barrier(
    engine::Image& screen_buffer, engine::TaskList& task_list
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
                        .src_access = vk::AccessFlagBits2::eShaderWrite,
                        .src_layout = vk::ImageLayout::eGeneral,
                        .dst_stage = vk::PipelineStageFlagBits2::eTransfer,
                        .dst_access = vk::AccessFlagBits2::eTransferRead,
                        .dst_layout = vk::ImageLayout::eTransferSrcOptimal,
                        .image = &screen_buffer,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                },
            .label = "Screen Buffer to Present Pipeline Barrier",
        }
    );
}

void pre_transparency_post_passes(
    engine::Image& screen_color,
    engine::Image& screen_buffer,
    engine::TaskList& task_list,
    engine::post::BloomPass& bloom_pass
)
{
    engine::post::add_bloom( &bloom_pass, task_list, screen_color, screen_buffer );

    engine::add_pipeline_barrier(
        task_list,
        engine::PipelineBarrierDescriptor {
            .buffer_barriers = { },
            .image_barriers =
                {
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eComputeShader,
                        .src_access = vk::AccessFlagBits2::eShaderRead,
                        .src_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                        .dst_stage = vk::PipelineStageFlagBits2::eTransfer,
                        .dst_access = vk::AccessFlagBits2::eTransferRead,
                        .dst_layout = vk::ImageLayout::eTransferSrcOptimal,
                        .image = &screen_color,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eComputeShader,
                        .src_access = vk::AccessFlagBits2::eShaderRead,
                        .src_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                        .dst_stage = vk::PipelineStageFlagBits2::eTransfer,
                        .dst_access = vk::AccessFlagBits2::eTransferWrite,
                        .dst_layout = vk::ImageLayout::eTransferDstOptimal,
                        .image = &screen_buffer,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                },
            .label = "Post Processing to Transparency Pipeline Barrier",
        }
    );

    // this is an unnecessary blit task that we should definitely remove when we clean
    // up post process. It's leftover from removing SSAO here.
    engine::add_blit_task(
        task_list,
        { .in_color = &screen_color, .out_color = &screen_buffer },
        "Screen Color to Screen Buffer Blit"
    );
}

void post_transparency_post_passes(
    UniformBuffer<ub_data::Camera>& camera_buffer,
    deferred::GBuffers& gbuffers,
    engine::Image& screen_color,
    engine::Image& screen_buffer,
    engine::Image& screen_history,
    engine::TaskList& task_list,
    engine::post::TAAPass& taa_pass,
    engine::post::TonemappingPass& tm_pass
)
{
    engine::add_pipeline_barrier(
        task_list,
        engine::PipelineBarrierDescriptor {
            .buffer_barriers = { },
            .image_barriers =
                {
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eTransfer,
                        .src_access = vk::AccessFlagBits2::eTransferRead,
                        .src_layout = vk::ImageLayout::eTransferSrcOptimal,
                        .dst_stage = vk::PipelineStageFlagBits2::eComputeShader,
                        .dst_access = vk::AccessFlagBits2::eShaderWrite,
                        .dst_layout = vk::ImageLayout::eGeneral,
                        .image = &screen_color,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        .src_access = vk::AccessFlagBits2::eColorAttachmentWrite,
                        .src_layout = vk::ImageLayout::eColorAttachmentOptimal,
                        .dst_stage = vk::PipelineStageFlagBits2::eComputeShader,
                        .dst_access = vk::AccessFlagBits2::eShaderRead,
                        .dst_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                        .image = &screen_buffer,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                            vk::PipelineStageFlagBits2::eLateFragmentTests,
                        .src_access = vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                        .src_layout = vk::ImageLayout::eDepthAttachmentOptimal,
                        .dst_stage = vk::PipelineStageFlagBits2::eComputeShader,
                        .dst_access = vk::AccessFlagBits2::eShaderRead,
                        .dst_layout = vk::ImageLayout::eDepthReadOnlyOptimal,
                        .image = &gbuffers.GBuffer_Depth,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_DEPTH,
                    },
                },
            .label = "Transparency to Tonemapping Pipeline Barrier",
        }
    );
    tm_pass = engine::post::add_tonemapping( screen_buffer, screen_color, task_list );

    engine::add_pipeline_barrier(
        task_list,
        engine::PipelineBarrierDescriptor {
            .buffer_barriers = { },
            .image_barriers =
                {
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eComputeShader,
                        .src_access = vk::AccessFlagBits2::eShaderRead,
                        .src_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                        .dst_stage = vk::PipelineStageFlagBits2::eComputeShader,
                        .dst_access = vk::AccessFlagBits2::eShaderWrite,
                        .dst_layout = vk::ImageLayout::eGeneral,
                        .image = &screen_buffer,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                    engine::ImageBarrier {
                        .src_stage = vk::PipelineStageFlagBits2::eComputeShader,
                        .src_access = vk::AccessFlagBits2::eShaderWrite,
                        .src_layout = vk::ImageLayout::eGeneral,
                        .dst_stage = vk::PipelineStageFlagBits2::eComputeShader,
                        .dst_access = vk::AccessFlagBits2::eShaderRead,
                        .dst_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                        .image = &screen_color,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                },
            .label = "Tonemapping to TAA Pipeline Barrier",
        }
    );
    taa_pass = engine::post::add_taa(
        screen_color,
        gbuffers.GBuffer_Depth,
        gbuffers.GBuffer_Velocity,
        screen_buffer,
        screen_history,
        task_list,
        camera_buffer
    );
}

}
