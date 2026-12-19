#pragma once

#include "../atmosphere_baker.hpp"
#include "../deferred.hpp"
#include "../engine/prepass.hpp"
#include "../engine/task_list.hpp"
#include "../engine/ub_data.hpp"
#include "../engine/uniform_buffer.hpp"
#include "engine/compute_task.hpp"
#include "engine/descriptor_set.hpp"
#include "engine/image.h"
#include "engine/pipeline.hpp"

namespace racecar::gui {

struct Gui;

}

namespace racecar::geometry {

constexpr float TERRAIN_TILE_WIDTH = 10.0f;
constexpr size_t TERRAIN_NUM_TILES = 100;
constexpr float TERRAIN_HALF_WIDTH = ( TERRAIN_NUM_TILES * TERRAIN_TILE_WIDTH ) / 2.0f;

constexpr size_t TERRAIN_RT_QUADS_PER_TILE = 5;
// matches terrain spacing in terrain_rt.cpp
constexpr float TERRAIN_HEIGHT_NORMAL_EPS = TERRAIN_TILE_WIDTH / float( TERRAIN_RT_QUADS_PER_TILE );

// TERRAIN_WORLD_SCALE in terrain_common.slang
constexpr float TERRAIN_WORLD_SCALE = 0.05f;

// Keep it simple for now
struct TerrainVertex {
    glm::vec3 position;
    glm::vec3 normal;
};

struct TerrainLightingInfo {
    UniformBuffer<ub_data::Camera>* camera_buffer;
    UniformBuffer<ub_data::Debug>* debug_buffer;

    atmosphere::AtmosphereBaker* atmosphere_baker;

    deferred::GBuffers* gbuffers;
    // engine::Image* GBuffer_Position;
    // engine::Image* GBuffer_Normal;
    // engine::Image* GBuffer_Albedo;
    // engine::Image* GBuffer_Packed_Data;
    engine::Image* color_attachment;
    engine::Image* lut_brdf;
};

struct TerrainPrepassInfo {
    UniformBuffer<ub_data::Camera>* camera_buffer;
    UniformBuffer<ub_data::Debug>* debug_buffer;

    deferred::GBuffers* gbuffers;

    // engine::Image* GBuffer_Position;
    // engine::Image* GBuffer_Normal;
    // engine::Image* GBuffer_Albedo;
    // engine::Image* GBuffer_Depth;
    // engine::Image* GBuffer_Packed_Data;
    // engine::Image* GBuffer_Velocity;

    engine::Image* glint_noise;

    engine::DescriptorSet* gamestate_desc_set;
};

struct Terrain {
    std::vector<TerrainVertex> vertices;
    std::vector<uint32_t> indices;
    geometry::GPUMeshBuffers mesh_buffers;

    // terrain data compute
    engine::Image terrain_computed_data_buffer; // height, normal.xz, road_dist
    engine::DescriptorSet terrain_computed_data_buffer_read_desc_set;
    engine::DescriptorSet terrain_computed_data_buffer_write_desc_set;
    engine::Pipeline terrain_compute_data_pipeline;
    engine::ComputeTask terrain_data_compute_task;

    // terrian prepass
    engine::DescriptorSet prepass_uniform_desc_set;
    engine::DescriptorSet prepass_texture_desc_set;
    engine::DescriptorSet prepass_sampler_desc_set;
    engine::DescriptorSet prepass_lut_desc_set;

    engine::DescriptorSet uniform_desc_set;
    engine::DescriptorSet texture_desc_set;
    engine::DescriptorSet lut_desc_set;
    engine::DescriptorSet sampler_desc_set;
#if RACECAR_RAY_TRACING
    engine::DescriptorSet* car_tlas_desc_set;
    engine::DescriptorSet* reflection_texture_desc_set;
#endif // RACECAR_RAY_TRACING
    engine::DescriptorSet* sun_visibility_desc_set = nullptr;
    engine::DescriptorSet* ao_read_desc_set = nullptr;
    engine::DescriptorSet* gamestate_desc_set = nullptr;

    engine::GfxTask terrain_prepass_task;
    engine::Pipeline terrain_prepass_pipeline;
    engine::Pipeline terrain_lighting_pipeline;

#if RACECAR_DEV
    engine::Pipeline terrain_wireframe_pipeline;
#endif

    UniformBuffer<ub_data::TerrainData> terrain_uniform;

    // Crap-ton of images. We need a bindless-texture solution or something.
    // Maybe one giant atlas will work, actually.
    engine::Image test_layer_mask;
    engine::Image grass_albedo_roughness;
    engine::Image grass_normal_ao;
    engine::Image asphalt_albedo_roughness;
    engine::Image asphalt_normal_ao;

    engine::Image terrain_noise;

    VkVertexInputBindingDescription vertex_binding_description = {
        .binding = gpu::binding::VERTEX_BUFFER,
        .stride = sizeof( TerrainVertex ),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };

    std::array<VkVertexInputAttributeDescription, 2> attribute_descriptions = { {
        { 0,
          gpu::binding::VERTEX_BUFFER,
          VK_FORMAT_R32G32B32_SFLOAT,
          offsetof( TerrainVertex, position ) },
        { 1,
          gpu::binding::VERTEX_BUFFER,
          VK_FORMAT_R32G32B32_SFLOAT,
          offsetof( TerrainVertex, normal ) },
    } };
};

void initialize_terrain(
    Terrain& terrain,
    const TerrainPrepassInfo& prepass_info,
    const TerrainLightingInfo& lighting_info
);

void initialize_terrain_draw_pipeline(
    Terrain& terrain,
    engine::DescriptorSet& sun_visibility_desc_set,
    engine::DescriptorSet& ao_read_desc_set
#if RACECAR_RAY_TRACING
    ,
    engine::DescriptorSet& car_tlas_desc_set,
    engine::DescriptorSet& reflection_texture_desc_set
#endif // RACECAR_RAY_TRACING
);

void terrain_precompute( Terrain& terrain, VkCommandBuffer precompute_cmdbuf );

void draw_terrain_prepass(
    Terrain& terrain,
    [[maybe_unused]] engine::DepthPrepassMS& depth_prepass_ms_task,
    engine::TaskList& task_list
);

void draw_terrain( Terrain& terrain, engine::TaskList& task_list );

#if RACECAR_DEV
void draw_terrain_wireframe(
    Terrain& terrain, engine::TaskList& task_list, engine::Image& screen_color
);
#endif

void update_terrain_uniform_buffer( gui::Gui& gui, geometry::Terrain& terrain );

}
