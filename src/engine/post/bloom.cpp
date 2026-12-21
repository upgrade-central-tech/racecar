#include "bloom.hpp"

#include "../../gpu/create.hpp"
#include "../../gui.hpp"
#include "../../log.hpp"
#include "../../settings.h"

namespace racecar::engine::post {

namespace {

constexpr std::string_view THRESHOLD_SHADER_PATH = "../shaders/post/bloom/threshold.spv";
constexpr std::string_view DOWNSAMPLE_SHADER_PATH = "../shaders/post/bloom/downsample.spv";
constexpr std::string_view UPSAMPLE_SHADER_PATH = "../shaders/post/bloom/upsample.spv";

}

void add_bloom( BloomPass* pass_out, TaskList& task_list, Image& inout, Image& write_only )
{
    const gpu::Common& vulkan = gpu::Common::GetConst( );
    const engine::State& engine = engine::State::GetConst( );
    BloomPass& pass = *pass_out;

    // The threshold pass samples inout and stores to write_only. Both arrive in the
    // correct layouts

    {
        VkExtent3D current_extent = {
            engine.swapchain.extent.width / 2,
            engine.swapchain.extent.height / 2,
            1,
        };

        for ( size_t i = 0; i < BloomPass::NUM_PASSES; ++i ) {
            pass.images[i] = engine::create_image(
                current_extent,
                VK_FORMAT_R16G16B16A16_SFLOAT,
                VK_IMAGE_TYPE_2D,
                VK_SAMPLE_COUNT_1_BIT,
                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT
            );

            engine::add_pipeline_barrier(
                task_list,
                {
                    .image_barriers =
                        {
                            {
                                .src_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                .src_access = vk::AccessFlagBits2::eNone,
                                .src_layout = vk::ImageLayout::eUndefined,
                                .dst_stage = vk::PipelineStageFlagBits2::eComputeShader,
                                .dst_access = vk::AccessFlagBits2::eShaderRead,
                                .dst_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                                .image = &pass.images[i],
                                .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                            },
                        },
                    .label = "Bloom Mips Init Pipeline Barrier",
                }
            );

            // Each progressive image has half resolution
            current_extent = { current_extent.width / 2, current_extent.height / 2, 1 };
        }
    }

    {
        pass.bloom_ub = create_uniform_buffer<ub_data::Bloom>( { }, engine.frame_overlap );

        engine::DescriptorSet uniform_desc_set = engine::generate_descriptor_set(
            { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER },
            VK_SHADER_STAGE_COMPUTE_BIT
        );
        engine::update_descriptor_set_uniform( uniform_desc_set, pass.bloom_ub, 0 );

        pass.uniform_desc_set = std::make_unique<engine::DescriptorSet>(
            std::move( uniform_desc_set )
        );
    }

    {
        engine::DescriptorSet sampler_desc_set = engine::generate_descriptor_set(
            { VK_DESCRIPTOR_TYPE_SAMPLER },
            VK_SHADER_STAGE_COMPUTE_BIT
        );
        engine::update_descriptor_set_sampler(
            sampler_desc_set,
            vulkan.global_samplers.linear_sampler,
            0
        );

        pass.sampler_desc_set = std::make_unique<engine::DescriptorSet>(
            std::move( sampler_desc_set )
        );
    }

    {
        engine::DescriptorSet threshold_desc_set = engine::generate_descriptor_set(
            { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE },
            VK_SHADER_STAGE_COMPUTE_BIT
        );
        engine::update_descriptor_set_image(
            threshold_desc_set,
            inout,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            0
        );
        engine::update_descriptor_set_image(
            threshold_desc_set,
            write_only,
            VK_IMAGE_LAYOUT_GENERAL,
            1
        );

        engine::Pipeline threshold_pipeline = engine::create_compute_pipeline(
            { threshold_desc_set.layouts[0], pass.uniform_desc_set->layouts[0] },
            gpu::create::shader_module( THRESHOLD_SHADER_PATH ),
            "threshold"
        );

        pass.threshold_desc_set = std::make_unique<engine::DescriptorSet>(
            std::move( threshold_desc_set )
        );

        engine::add_cs_task(
            task_list,
            {
                .pipeline = threshold_pipeline,
                .descriptor_sets = { pass.threshold_desc_set.get( ), pass.uniform_desc_set.get( ) },
                .group_size =
                    {
                        ( engine.swapchain.extent.width + 7 ) / 8,
                        ( engine.swapchain.extent.height + 7 ) / 8,
                        1,
                    },
            },
            "Bloom Threshold"
        );
    }

    VkShaderModule downsample_shader = gpu::create::shader_module( DOWNSAMPLE_SHADER_PATH );

    for ( size_t i = 0; i < BloomPass::NUM_PASSES; ++i ) {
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
                            .dst_stage = vk::PipelineStageFlagBits2::eComputeShader,
                            .dst_access = vk::AccessFlagBits2::eShaderRead,
                            .dst_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                            .image = i == 0 ? &write_only : &pass.images[i - 1],
                            .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                        },
                        engine::ImageBarrier {
                            .src_stage = vk::PipelineStageFlagBits2::eComputeShader,
                            .src_access = vk::AccessFlagBits2::eShaderRead,
                            .src_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                            .dst_stage = vk::PipelineStageFlagBits2::eComputeShader,
                            .dst_access = vk::AccessFlagBits2::eShaderWrite,
                            .dst_layout = vk::ImageLayout::eGeneral,
                            .image = &pass.images[i],
                            .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                        },
                    },
                .label = "Bloom Downsample Pipeline Barrier",
            }
        );

        const Image& input_image = i == 0 ? write_only : pass.images[i - 1];
        VkExtent3D output_extent = pass.images[i].image_extent;

        engine::DescriptorSet downsample_desc_set = engine::generate_descriptor_set(
            { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE },
            VK_SHADER_STAGE_COMPUTE_BIT
        );
        engine::update_descriptor_set_image(
            downsample_desc_set,
            input_image,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            0
        );
        engine::update_descriptor_set_image(
            downsample_desc_set,
            pass.images[i],
            VK_IMAGE_LAYOUT_GENERAL,
            1
        );

        engine::Pipeline downsample_pipeline = engine::create_compute_pipeline(
            {
                downsample_desc_set.layouts[0],
                pass.uniform_desc_set->layouts[0],
                pass.sampler_desc_set->layouts[0],
            },
            downsample_shader,
            "downsample"
        );

        pass.downsample_desc_sets[i] = std::make_unique<engine::DescriptorSet>(
            std::move( downsample_desc_set )
        );

        engine::add_cs_task(
            task_list,
            {
                .pipeline = downsample_pipeline,
                .descriptor_sets =
                    {
                        pass.downsample_desc_sets[i].get( ),
                        pass.uniform_desc_set.get( ),
                        pass.sampler_desc_set.get( ),
                    },
                .group_size =
                    { ( output_extent.width + 7 ) / 8, ( output_extent.height + 7 ) / 8, 1 },
            },
            "Bloom Downsample"
        );
    }

    VkShaderModule upsample_shader = gpu::create::shader_module( UPSAMPLE_SHADER_PATH );

    for ( int signed_i = BloomPass::NUM_PASSES - 1; signed_i >= 0; --signed_i ) {
        size_t i = static_cast<size_t>( signed_i );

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
                            .dst_stage = vk::PipelineStageFlagBits2::eComputeShader,
                            .dst_access = vk::AccessFlagBits2::eShaderRead,
                            .dst_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                            .image = &pass.images[i],
                            .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                        },
                        engine::ImageBarrier {
                            .src_stage = vk::PipelineStageFlagBits2::eComputeShader,
                            .src_access = vk::AccessFlagBits2::eShaderRead,
                            .src_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                            .dst_stage = vk::PipelineStageFlagBits2::eComputeShader,
                            .dst_access = vk::AccessFlagBits2::eShaderWrite,
                            .dst_layout = vk::ImageLayout::eGeneral,
                            .image = i == 0 ? &inout : &pass.images[i - 1],
                            .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                        },
                    },
                .label = "Bloom Upsample Pipeline Barrier",
            }
        );

        const Image& output_image = i == 0 ? inout : pass.images[i - 1];
        VkExtent3D output_extent = output_image.image_extent;

        engine::DescriptorSet upsample_desc_set = engine::generate_descriptor_set(
            { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE },
            VK_SHADER_STAGE_COMPUTE_BIT
        );
        engine::update_descriptor_set_image(
            upsample_desc_set,
            pass.images[i],
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            0
        );
        engine::update_descriptor_set_image(
            upsample_desc_set,
            output_image,
            VK_IMAGE_LAYOUT_GENERAL,
            1
        );

        engine::Pipeline upsample_pipeline = engine::create_compute_pipeline(
            {
                upsample_desc_set.layouts[0],
                pass.uniform_desc_set->layouts[0],
                pass.sampler_desc_set->layouts[0],
            },
            upsample_shader,
            "upsample"
        );

        size_t desc_set_idx = BloomPass::NUM_PASSES - 1 - i;
        pass.upsample_desc_sets[desc_set_idx] = std::make_unique<engine::DescriptorSet>(
            std::move( upsample_desc_set )
        );

        engine::add_cs_task(
            task_list,
            {
                .pipeline = upsample_pipeline,
                .descriptor_sets =
                    {
                        pass.upsample_desc_sets[desc_set_idx].get( ),
                        pass.uniform_desc_set.get( ),
                        pass.sampler_desc_set.get( ),
                    },
                .group_size =
                    { ( output_extent.width + 7 ) / 8, ( output_extent.height + 7 ) / 8, 1 },
            },
            "Bloom Upsample"
        );
    }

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
                        .dst_stage = vk::PipelineStageFlagBits2::eComputeShader,
                        .dst_access = vk::AccessFlagBits2::eShaderRead,
                        .dst_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                        .image = &inout,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                },
            .label = "Bloom Output Pipeline Barrier",
        }
    );

    log::info( "[Post] Added bloom pass!" );
}

void update_bloom_uniform_buffer( const gui::Gui& gui, engine::post::BloomPass& bloom_pass )
{
    const engine::State& engine = engine::State::GetConst( );
    ub_data::Bloom bloom_ub = bloom_pass.bloom_ub.get_data( );

    bloom_ub.enable = RuntimeSettings::GetEnabled( RacecarSettings::ENABLE_BLOOM ) ? 1 : 0;
    bloom_ub.threshold = gui.bloom.threshold;
    bloom_ub.filter_radius = gui.bloom.filter_radius;

    bloom_pass.bloom_ub.set_data( bloom_ub );
    bloom_pass.bloom_ub.update( engine.get_frame_index( ) );
}

}
