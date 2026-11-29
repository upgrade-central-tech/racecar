#include "terrain.hpp"

#include "../engine/gfx_task.hpp"
#include "../engine/image.h"
#include "../engine/task_list.hpp"
#include "../geometry/gpu_mesh_buffers.hpp"
#include "../gui.hpp"
#include "../vk/create.hpp"
#include "engine/compute_task.hpp"
#include "engine/descriptor_set.hpp"
#include "engine/gfx_task.hpp"
#include "engine/image.h"
#include "engine/pipeline.hpp"
#include "engine/pipeline_barrier.hpp"
#include "engine/state.hpp"
#include "engine/task_list.hpp"
#include "settings.h"
#include "vk/create.hpp"

#include <glm/ext/vector_float4.hpp>
#include <vulkan/vulkan_core.h>

const std::filesystem::path
    TERRAIN_SHADER_PREPASS_MODULE_PATH = "../shaders/terrain/terrain_prepass.spv";
const std::filesystem::path
    TERRAIN_SHADER_LIGHTING_MODULE_PATH = "../shaders/terrain/cs_terrain_draw.spv";
const std::filesystem::path
    TERRAIN_DATA_COMPUTE_MODULE_PATH = "../shaders/terrain/terrain_data_compute.spv";

// TEST FILE PATHS...
const std::filesystem::path TEST_LAYER_MASK_PATH = "../assets/LUT/test_terrain_map.bmp";
const std::filesystem::path
    TEST_GRASS_ALBEDO_ROUGHNESS_PATH = "../assets/terrain/better_grass/grass_albedo_roughness.png";
const std::filesystem::path
    TEST_GRASS_NORMAL_AO_PATH = "../assets/terrain/better_grass/grass_normal_ao.png";

const std::filesystem::path
    TEST_ASPHALT_ALBEDO_ROUGHNESS_PATH = "../assets/terrain/asphalt_albedo_roughness.png";
const std::filesystem::path TEST_ASPHALT_NORMAL_AO_PATH = "../assets/terrain/asphalt_normal_ao.png";

const std::filesystem::path TERRAIN_NOISE_PAPTH = "../assets/LUT/terrain_noise.jpg";

namespace racecar::geometry {

void initialize_terrain(
    Terrain& terrain,
    const TerrainPrepassInfo& prepass_info,
    const TerrainLightingInfo& lighting_info
)
{
    vk::Common& vulkan = vk::Common::GetMut( );
    const engine::State& engine = engine::State::GetConst( );
    // Generate enough information for just one planar quad. Expand it later on arbitrarily
    [[maybe_unused]] int32_t size = 1;

    // float scale = 10.0f;
    float offset_y = 0.0f;

    terrain.vertices.clear( );
    terrain.indices.clear( );

    const float half_width = TERRAIN_HALF_WIDTH;

    // Generate vertices
    for ( size_t z = 0; z <= TERRAIN_NUM_TILES; ++z ) {
        for ( size_t x = 0; x <= TERRAIN_NUM_TILES; ++x ) {
            float xpos = float( x ) * TERRAIN_TILE_WIDTH - half_width;
            float zpos = float( z ) * TERRAIN_TILE_WIDTH - half_width;
            terrain.vertices.push_back( {
                glm::vec3(
                    xpos,
                    ( x == TERRAIN_NUM_TILES && z == TERRAIN_NUM_TILES ) ? offset_y + 1.0
                                                                         : offset_y,
                    zpos
                ),
                glm::vec3( 0, 1, 0 ),
            } );
        }
    }

    // Generate indices
    for ( size_t z = 0; z < TERRAIN_NUM_TILES; ++z ) {
        for ( size_t x = 0; x < TERRAIN_NUM_TILES; ++x ) {
            unsigned int top_left = (unsigned int)( z * ( TERRAIN_NUM_TILES + 1 ) + x );
            unsigned int top_right = (unsigned int)( top_left + 1 );
            unsigned int bottom_left = (unsigned int)( ( z + 1 ) * ( TERRAIN_NUM_TILES + 1 ) + x );
            unsigned int bottom_right = (unsigned int)( bottom_left + 1 );

            terrain.indices.push_back( top_left ); // [0] TL
            terrain.indices.push_back( top_right ); // [1] TR
            terrain.indices.push_back( bottom_left ); // [2] BL
            terrain.indices.push_back( bottom_right ); // [3] BR
        }
    }

    // Create respective mesh buffers using CPU data
    geometry::create_mesh_buffers(
        terrain.mesh_buffers,
        sizeof( TerrainVertex ) * terrain.vertices.size( ),
        sizeof( int32_t ) * terrain.indices.size( )
    );

    // Upload to GPU
    geometry::upload_mesh_buffers(
        terrain.mesh_buffers,
        terrain.vertices.data( ),
        terrain.indices.data( )
    );

    // Build descriptors
    terrain.prepass_uniform_desc_set = engine::generate_descriptor_set(
        {
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, // Camera data
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, // Debug data
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, // Terrain data
        },
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT |
            VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT | VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT
    );

    terrain.terrain_uniform = create_uniform_buffer<ub_data::TerrainData>(
        { },
        engine.frame_overlap
    );

    terrain.test_layer_mask = engine::create_image_from_load(
        TEST_LAYER_MASK_PATH,
        2,
        VK_FORMAT_R8G8_UNORM,
        false
    );

    terrain.grass_albedo_roughness = engine::create_image_from_load(
        TEST_GRASS_ALBEDO_ROUGHNESS_PATH,
        4,
        VK_FORMAT_R8G8B8A8_SRGB,
        true
    );

    terrain.grass_normal_ao = engine::create_image_from_load(
        TEST_GRASS_NORMAL_AO_PATH,
        4,
        VK_FORMAT_R16G16B16A16_SFLOAT,
        true
    );

    terrain.asphalt_albedo_roughness = engine::create_image_from_load(
        TEST_ASPHALT_ALBEDO_ROUGHNESS_PATH,
        4,
        VK_FORMAT_R8G8B8A8_SRGB,
        true
    );

    terrain.asphalt_normal_ao = engine::create_image_from_load(
        TEST_ASPHALT_NORMAL_AO_PATH,
        4,
        VK_FORMAT_R16G16B16A16_SFLOAT,
        true
    );

    terrain.terrain_noise = engine::create_image_from_load(
        TERRAIN_NOISE_PAPTH,
        2,
        VK_FORMAT_R8G8_UNORM,
        true
    );

    // ============================================================================================
    // Prepass resources
    // ============================================================================================

    engine::update_descriptor_set_uniform(
        terrain.prepass_uniform_desc_set,
        *prepass_info.camera_buffer,
        0
    );
    engine::update_descriptor_set_uniform(
        terrain.prepass_uniform_desc_set,
        *prepass_info.debug_buffer,
        1
    );
    engine::update_descriptor_set_uniform(
        terrain.prepass_uniform_desc_set,
        terrain.terrain_uniform,
        2
    );

    terrain.terrain_prepass_task = {
        .color_attachments =
            {
                &prepass_info.gbuffers->GBuffer_Position,
                &prepass_info.gbuffers->GBuffer_Normal,
                &prepass_info.gbuffers->GBuffer_Albedo,
                &prepass_info.gbuffers->GBuffer_Packed_Data,
                &prepass_info.gbuffers->GBuffer_Velocity,
            },
        .depth_image = &prepass_info.gbuffers->GBuffer_Depth,
        .extent = engine.swapchain.extent,
    };

    terrain.prepass_texture_desc_set = engine::generate_descriptor_set(
        {
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // LAYER MASK
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // GRASS ALBEDO + ROUGHNESS
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // GRASS NORMAL + AO
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // ASPHALT ALBEDO + ROUGHNESS
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // ASPHALT NOMRAL + AO
        },
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT |
            VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT | VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT
    );

    terrain.prepass_sampler_desc_set = engine::generate_descriptor_set(
        {
            VK_DESCRIPTOR_TYPE_SAMPLER,
        },
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT |
            VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT | VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT
    );

    engine::update_descriptor_set_image(
        terrain.prepass_texture_desc_set,
        terrain.test_layer_mask,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        0
    );
    engine::update_descriptor_set_image(
        terrain.prepass_texture_desc_set,
        terrain.grass_albedo_roughness,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        1
    );
    engine::update_descriptor_set_image(
        terrain.prepass_texture_desc_set,
        terrain.grass_normal_ao,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        2
    );
    engine::update_descriptor_set_image(
        terrain.prepass_texture_desc_set,
        terrain.asphalt_albedo_roughness,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        3
    );
    engine::update_descriptor_set_image(
        terrain.prepass_texture_desc_set,
        terrain.asphalt_normal_ao,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        4
    );

    engine::update_descriptor_set_sampler(
        terrain.prepass_sampler_desc_set,
        vulkan.global_samplers.linear_sampler,
        0
    );

    terrain.prepass_lut_desc_set = engine::generate_descriptor_set(
        {
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // Glint noise texture
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // Terrain noise texture
        },
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT
    );

    engine::update_descriptor_set_image(
        terrain.prepass_lut_desc_set,
        *prepass_info.glint_noise,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        0
    );
    engine::update_descriptor_set_image(
        terrain.prepass_lut_desc_set,
        terrain.terrain_noise,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        1
    );

    // terrain data compute pass initialization
    terrain.terrain_computed_data_buffer = engine::create_image(
        VkExtent3D {
            .width = 1024,
            .height = 1024,
            .depth = 1,
        },
        VK_FORMAT_R16G16B16A16_SFLOAT,
        VK_IMAGE_TYPE_2D,
        VK_SAMPLE_COUNT_1_BIT,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT
    );

    terrain.terrain_computed_data_buffer_write_desc_set = engine::generate_descriptor_set(
        {
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        },
        VK_SHADER_STAGE_COMPUTE_BIT
    );

    terrain.terrain_computed_data_buffer_read_desc_set = engine::generate_descriptor_set(
        {
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        },
        VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT |
            VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT | VK_SHADER_STAGE_FRAGMENT_BIT
    );

    engine::update_descriptor_set_image(
        terrain.terrain_computed_data_buffer_write_desc_set,
        terrain.terrain_computed_data_buffer,
        VK_IMAGE_LAYOUT_GENERAL,
        0
    );
    engine::update_descriptor_set_image(
        terrain.terrain_computed_data_buffer_read_desc_set,
        terrain.terrain_computed_data_buffer,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        0
    );

    terrain.gamestate_desc_set = prepass_info.gamestate_desc_set;

    try {
        terrain.terrain_prepass_pipeline = engine::create_gfx_pipeline(
            engine::get_vertex_input_state_create_info( terrain ),
            {
                terrain.prepass_uniform_desc_set.layouts[0],
                terrain.prepass_texture_desc_set.layouts[0],
                terrain.prepass_sampler_desc_set.layouts[0],
                terrain.prepass_lut_desc_set.layouts[0],
                terrain.gamestate_desc_set->layouts[0],
                terrain.terrain_computed_data_buffer_read_desc_set.layouts[0],
            },
            {
                VK_FORMAT_R16G16B16A16_SFLOAT, // POSITION
                VK_FORMAT_R16G16B16A16_SFLOAT, // NORMAL
                VK_FORMAT_R16G16B16A16_SFLOAT, // ALBEDO
                VK_FORMAT_R16G16B16A16_SFLOAT, // PACKED DATA
                VK_FORMAT_R16G16_SFLOAT, // VELOCITY
            },
            VK_SAMPLE_COUNT_1_BIT,
            false,
            true,
            vk::create::shader_module( TERRAIN_SHADER_PREPASS_MODULE_PATH ),
            engine::ShaderEntryPointStrings::defaults( ),
            true,
            false
        );
    } catch ( const Exception& ex ) {
        log::error( "Failed to create terrain prepass graphics pipeline: {}", ex.what( ) );
        throw;
    }

#if RACECAR_DEV
    terrain.terrain_wireframe_pipeline = engine::create_gfx_pipeline(
        engine::get_vertex_input_state_create_info( terrain ),
        {
            terrain.prepass_uniform_desc_set.layouts[0],
            terrain.prepass_texture_desc_set.layouts[0],
            terrain.prepass_sampler_desc_set.layouts[0],
            terrain.prepass_lut_desc_set.layouts[0],
            terrain.gamestate_desc_set->layouts[0],
            terrain.terrain_computed_data_buffer_read_desc_set.layouts[0],
        },
        {
            VK_FORMAT_R16G16B16A16_SFLOAT, // SWAPCHAIN
        },
        VK_SAMPLE_COUNT_1_BIT,
        false,
        false,
        vk::create::shader_module( TERRAIN_SHADER_PREPASS_MODULE_PATH ),
        {
            .vertex_entry_name = engine::DEFAULT_VERTEX_ENTRY_NAME,
            .tess_control_entry_name = engine::DEFAULT_TESS_CONTROL_ENTRY_NAME,
            .tess_eval_entry_name = engine::DEFAULT_TESS_EVAL_ENTRY_NAME,
            .fragment_entry_name = "line_white",
        },
        true,
        true
    );
#endif

    // ============================================================================================
    // Lighting pass resources
    // ============================================================================================

    terrain.uniform_desc_set = engine::generate_descriptor_set(
        {
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, // Camera data
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, // Debug data
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, // Terrain data
        },
        VK_SHADER_STAGE_COMPUTE_BIT
    );

    terrain.texture_desc_set = engine::generate_descriptor_set(
        {
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // GBuffer Position
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // GBuffer Normal + AO
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // GBuffer Albedo + Roughness
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // GBuffer Packed data
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        },
        VK_SHADER_STAGE_COMPUTE_BIT
    );

    terrain.lut_desc_set = engine::generate_descriptor_set(
        {
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // Octahedral sky
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // Octahedral sky mips
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // BRDF_LUT
        },
        VK_SHADER_STAGE_COMPUTE_BIT
    );

    terrain.sampler_desc_set = engine::generate_descriptor_set(
        {
            VK_DESCRIPTOR_TYPE_SAMPLER,
        },
        VK_SHADER_STAGE_COMPUTE_BIT
    );

    // Uniform assignments
    engine::update_descriptor_set_uniform(
        terrain.uniform_desc_set,
        *lighting_info.camera_buffer,
        0
    );
    engine::update_descriptor_set_uniform(
        terrain.uniform_desc_set,
        *lighting_info.debug_buffer,
        1
    );
    engine::update_descriptor_set_uniform( terrain.uniform_desc_set, terrain.terrain_uniform, 2 );

    // Material image assignments
    engine::update_descriptor_set_image(
        terrain.texture_desc_set,
        lighting_info.gbuffers->GBuffer_Position,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        0
    );
    engine::update_descriptor_set_image(
        terrain.texture_desc_set,
        lighting_info.gbuffers->GBuffer_Normal,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        1
    );
    engine::update_descriptor_set_image(
        terrain.texture_desc_set,
        lighting_info.gbuffers->GBuffer_Albedo,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        2
    );
    engine::update_descriptor_set_image(
        terrain.texture_desc_set,
        lighting_info.gbuffers->GBuffer_Packed_Data,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        3
    );
    engine::update_descriptor_set_image(
        terrain.texture_desc_set,
        *lighting_info.color_attachment,
        VK_IMAGE_LAYOUT_GENERAL,
        4
    );

    // LUT desc assignments
    engine::update_descriptor_set_image(
        terrain.lut_desc_set,
        lighting_info.atmosphere_baker->octahedral_sky,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        0
    );
    engine::update_descriptor_set_image(
        terrain.lut_desc_set,
        lighting_info.atmosphere_baker->octahedral_sky_mips,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        1
    );
    engine::update_descriptor_set_image(
        terrain.lut_desc_set,
        *lighting_info.lut_brdf,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        2
    );

    // Sampler assignments
    engine::update_descriptor_set_sampler(
        terrain.sampler_desc_set,
        vulkan.global_samplers.linear_sampler,
        0
    );

    terrain.terrain_compute_data_pipeline = engine::create_compute_pipeline(
        {
            terrain.prepass_uniform_desc_set.layouts[0],
            terrain.sampler_desc_set.layouts[0],
            terrain.gamestate_desc_set->layouts[0],
            terrain.terrain_computed_data_buffer_write_desc_set.layouts[0],
        },
        vk::create::shader_module( TERRAIN_DATA_COMPUTE_MODULE_PATH ),
        "cs_terrain_data_compute"
    );

    terrain.terrain_data_compute_task = engine::ComputeTask {
        .pipeline = terrain.terrain_compute_data_pipeline,
        .descriptor_sets =
            {
                &terrain.prepass_uniform_desc_set,
                &terrain.sampler_desc_set,
                terrain.gamestate_desc_set,
                &terrain.terrain_computed_data_buffer_write_desc_set,
            },
        .group_size = glm::ivec3(
            terrain.terrain_computed_data_buffer.image_extent.width / 8,
            terrain.terrain_computed_data_buffer.image_extent.height / 8,
            1
        ),
    };
}

void initialize_terrain_draw_pipeline(
    Terrain& terrain,
    engine::DescriptorSet& sun_visibility_desc_set,
    engine::DescriptorSet& ao_read_desc_set
#if RACECAR_RAY_TRACING
    ,
    engine::DescriptorSet& car_tlas_desc_set,
    engine::DescriptorSet& reflection_texture_desc_set
#endif // RACECAR_RAY_TRACING
)
{
    terrain.sun_visibility_desc_set = &sun_visibility_desc_set;
    terrain.ao_read_desc_set = &ao_read_desc_set;

#if RACECAR_RAY_TRACING
    terrain.car_tlas_desc_set = &car_tlas_desc_set;
    terrain.reflection_texture_desc_set = &reflection_texture_desc_set;
#endif // RACECAR_RAY_TRACING

    terrain.terrain_lighting_pipeline = engine::create_compute_pipeline(
        {
            terrain.uniform_desc_set.layouts[0],
            terrain.texture_desc_set.layouts[0],
            terrain.lut_desc_set.layouts[0],
            terrain.sampler_desc_set.layouts[0],
#if RACECAR_RAY_TRACING
            terrain.car_tlas_desc_set->layouts[0],
            terrain.reflection_texture_desc_set->layouts[0],
#endif // RACECAR_RAY_TRACING
            terrain.sun_visibility_desc_set->layouts[0],
            terrain.ao_read_desc_set->layouts[0],
        },
        vk::create::shader_module( TERRAIN_SHADER_LIGHTING_MODULE_PATH ),
        "cs_terrain_draw"
    );
}

// Predication functions
namespace {

bool terrain_wireframe_is_on( )
{
    return RuntimeSettings::GetEnabled( RacecarSettings::TERRAIN_WIREFRAME_VIEW );
}

bool terrain_wireframe_is_off( ) { return !terrain_wireframe_is_on( ); }

}

void terrain_precompute(
    [[maybe_unused]] Terrain& terrain, [[maybe_unused]] VkCommandBuffer precompute_cmdbuf
)
{
    // Nothing to precompute. The terrain acceleration structures used to be built here, but
    // they described the flat, undisplaced control grid rather than the surface the domain
    // shader actually produces, so they were removed.
}

void draw_terrain_prepass(
    Terrain& terrain,
    [[maybe_unused]] engine::DepthPrepassMS& depth_prepass_ms_task,
    engine::TaskList& task_list
)
{
    // The deferred set-up makes this really complicated, because this means that
    // the rendering for this can't be done in its own shader.
    //
    // https://advances.realtimerendering.com/s2023/Etienne(ATVI)-Large%20Scale%20Terrain%20Rendering%20with%20notes%20(Advances%202023).pdf
    // Slide 24 notes that terrain writes to the depth buffer
    // Geometric normal is also written to a g-buffer
    // We write to the GBuffer_Position, but we need to specifically modify the stencil bit s.t it
    // it has ID 2 for terrain. In the opaque pass, "terrain is deferred rendered"

    // For now, since we don't have a stencil setup, I think it's possible to use the alpha channel
    // in the position GBuffer to store an ID, s.t 0 is nothing, 1 is car shading, and 2 is terrain.
    // Writes to the GBuffer depth and GBuffer normals for now

    // terrain data precompute
    engine::add_pipeline_barrier(
        task_list,
        engine::PipelineBarrierDescriptor {
            .image_barriers =
                {
                    engine::ImageBarrier {
                        .src_stage = VK_PIPELINE_STAGE_2_NONE,
                        .src_access = VK_ACCESS_2_NONE,
                        .src_layout = VK_IMAGE_LAYOUT_UNDEFINED,
                        .dst_stage = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        .dst_access = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                        .dst_layout = VK_IMAGE_LAYOUT_GENERAL,
                        .image = &terrain.terrain_computed_data_buffer,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                },
            .label = "Terrain Compute Data to Write Barrier",
        }
    );

    engine::add_cs_task(
        task_list,
        terrain.terrain_data_compute_task,
        "Terrain Data Compute Task"
    );

    engine::add_pipeline_barrier(
        task_list,
        engine::PipelineBarrierDescriptor {
            .image_barriers =
                {
                    engine::ImageBarrier {
                        .src_stage = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        .src_access = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                        .src_layout = VK_IMAGE_LAYOUT_GENERAL,
                        .dst_stage = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                            VK_PIPELINE_STAGE_2_TESSELLATION_CONTROL_SHADER_BIT |
                            VK_PIPELINE_STAGE_2_TESSELLATION_EVALUATION_SHADER_BIT,
                        .dst_access = VK_ACCESS_2_SHADER_READ_BIT,
                        .dst_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        .image = &terrain.terrain_computed_data_buffer,
                        .range = engine::VK_IMAGE_SUBRESOURCE_RANGE_DEFAULT_COLOR,
                    },
                },
            .label = "Terrain Compute Data to Read Barrier",
        }
    );

    engine::DrawResourceDescriptor draw_descriptor = {
        .vertex_buffers = { terrain.mesh_buffers.vertex_buffer.handle },
        .index_buffer = terrain.mesh_buffers.index_buffer.handle,
        .vertex_buffer_offsets = { 0 },
        .index_count = static_cast<uint32_t>( terrain.indices.size( ) ),
    };

    terrain.terrain_prepass_task.draw_tasks.push_back( {
        .draw_resource_descriptor = draw_descriptor,
        .descriptor_sets =
            {
                &terrain.prepass_uniform_desc_set,
                &terrain.prepass_texture_desc_set,
                &terrain.prepass_sampler_desc_set,
                &terrain.prepass_lut_desc_set,
                terrain.gamestate_desc_set,
                &terrain.terrain_computed_data_buffer_read_desc_set,
            },
        .pipeline = terrain.terrain_prepass_pipeline,
    } );

    engine::add_gfx_task(
        task_list,
        terrain.terrain_prepass_task,
        "Terrain Prepass",
        &terrain_wireframe_is_off
    );

    // ATM the terrain does not draw to the depth multisampled prepass
    // PushDepthPrepassMS( depth_prepass_ms_task, draw_descriptor );
}

void draw_terrain( Terrain& terrain, engine::TaskList& task_list )
{
    const engine::State& engine = engine::State::GetConst( );
    // Can we assume the color_attachment, by this point, is in a write-only state?

    uint32_t dispatch_x = ( engine.swapchain.extent.width + 7 ) / 8;
    uint32_t dispatch_y = ( engine.swapchain.extent.height + 7 ) / 8;

    glm::ivec3 dispatch_dims = glm::ivec3( dispatch_x, dispatch_y, 1 );

    // Full-screen quad draw.
    engine::ComputeTask cs_terrain_draw_task = {
        terrain.terrain_lighting_pipeline,
        {
            &terrain.uniform_desc_set,
            &terrain.texture_desc_set,
            &terrain.lut_desc_set,
            &terrain.sampler_desc_set,
#if RACECAR_RAY_TRACING
            terrain.car_tlas_desc_set,
            terrain.reflection_texture_desc_set,
#endif // RACECAR_RAY_TRACING
            terrain.sun_visibility_desc_set,
            terrain.ao_read_desc_set,
        },
        dispatch_dims,
    };

    engine::add_cs_task(
        task_list,
        cs_terrain_draw_task,
        "Terrain Draw",
        &terrain_wireframe_is_off
    );
}

#if RACECAR_DEV
void draw_terrain_wireframe(
    Terrain& terrain, engine::TaskList& task_list, engine::Image& screen_color
)
{
    engine::GfxTask terrain_wireframe_gfx_task = {
        .color_attachments = { &screen_color },
        .extent = engine::State::GetConst( ).swapchain.extent,
    };

    engine::DrawResourceDescriptor draw_descriptor = {
        .vertex_buffers = { terrain.mesh_buffers.vertex_buffer.handle },
        .index_buffer = terrain.mesh_buffers.index_buffer.handle,
        .vertex_buffer_offsets = { 0 },
        .index_count = static_cast<uint32_t>( terrain.indices.size( ) ),
    };

    terrain_wireframe_gfx_task.draw_tasks.push_back( {
        .draw_resource_descriptor = draw_descriptor,
        .descriptor_sets =
            {
                &terrain.prepass_uniform_desc_set,
                &terrain.prepass_texture_desc_set,
                &terrain.prepass_sampler_desc_set,
                &terrain.prepass_lut_desc_set,
                terrain.gamestate_desc_set,
                &terrain.terrain_computed_data_buffer_read_desc_set,
            },
        .pipeline = terrain.terrain_wireframe_pipeline,
    } );

    engine::add_gfx_task(
        task_list,
        terrain_wireframe_gfx_task,
        "Terrain Wireframe Draw",
        &terrain_wireframe_is_on
    );
}
#endif

void update_terrain_uniform_buffer( gui::Gui& gui, geometry::Terrain& terrain )
{
    const engine::State& engine = engine::State::GetConst( );
    ub_data::TerrainData terrain_ub = terrain.terrain_uniform.get_data( );

    // Final param packs the offset

    terrain_ub.packed_floats0 = glm::vec4(
        gui.terrain.enable_gt7_ao ? 1.0f : 0.0f,
        gui.terrain.shadowing_only ? 1.0f : 0.0f,
        gui.terrain.roughness_only ? 1.0f : 0.0f,
        RuntimeSettings::GetEnabled( RacecarSettings::TERRAIN_FRUSTUM_CULLING ) ? 1.0f : 0.0f
    );

    terrain_ub.terrain_data0 = glm::vec4(
        gui.terrain.gt7_local_shadow_strength,
        gui.terrain.wetness,
        gui.terrain.snow,
        0.0f
    );

    //  for now, temp hard-code the UV scrolling direction
    glm::vec2 scroll_direction = glm::vec2( 0.0f, 1.0f );

    glm::vec2 offset_XY = engine.gamestate.world_position * TERRAIN_WORLD_SCALE;

    glm::vec2 prev_offset_XY = engine.rendered_frames == 0 ? offset_XY
                                                           : glm::vec2( terrain_ub.terrain_data1 );
    terrain_ub.terrain_data2 = glm::vec4( prev_offset_XY, 0.0f, 0.0f );

    terrain_ub.terrain_data1 = glm::vec4( offset_XY, scroll_direction );

    float road_width = RuntimeSettings::GetFloat( RacecarSettings::TERRAIN_ROAD_WIDTH );
    float blend_width = RuntimeSettings::GetFloat( RacecarSettings::TERRAIN_BLEND_WIDTH );
    float distance_fog = RuntimeSettings::GetEnabled( RacecarSettings::TERRAIN_DISTANCE_FOG )
        ? 1.0f
        : 0.0f;
    terrain_ub.packed_floats1 = glm::vec4(
        road_width,
        blend_width,
        TERRAIN_HEIGHT_NORMAL_EPS,
        distance_fog
    );

    terrain.terrain_uniform.set_data( terrain_ub );
    terrain.terrain_uniform.update( engine.get_frame_index( ) );
}

}
