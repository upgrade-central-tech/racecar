#pragma once

#if RACECAR_RAY_TRACING

#include "../atmosphere_baker.hpp"
#include "../context.hpp"
#include "../engine/descriptor_set.hpp"
#include "../engine/state.hpp"
#include "../engine/ub_data.hpp"
#include "../engine/uniform_buffer.hpp"
#include "../geometry/scene_mesh.hpp"
#include "../gpu/ray_tracing.hpp"
#include "scene.hpp"

#include <vector>

namespace racecar {

void alloc_blases(
    const std::vector<const scene::Primitive*>& prims,
    const geometry::scene::Mesh& scene_mesh,
    ub_data::BLASOffsets* ret_blas_offsets
);

void create_objects( std::vector<glm::mat4>& transforms, std::vector<gpu::rt::Object>& objects );

engine::DescriptorSet create_accel_structure_desc_set( );

void alloc_car_tlas( const std::vector<gpu::rt::Object>& objects );

void build_car_blases( VkCommandBuffer& precompute_cmdbuf );

void build_car_tlas( VkCommandBuffer& precompute_cmdbuf );

void update_car_tlas(
    VkCommandBuffer cmd_buf,
    std::vector<gpu::rt::Object>& objects,
    const std::vector<const scene::Primitive*>& prims,
    const std::vector<UniformBuffer<ub_data::ModelMat>>& model_mat_uniform_buffers
);

gpu::mem::AllocatedBuffer create_padded_vertex_data_buffer( geometry::scene::Mesh& scene_mesh );

engine::DescriptorSet create_car_desc_set(
    geometry::scene::Mesh& scene_mesh,
    gpu::mem::AllocatedBuffer& padded_vertex_data_buffer,
    UniformBuffer<ub_data::BLASOffsets>& offset_data,
    engine::Image& lut_brdf,
    atmosphere::AtmosphereBaker& atms_baker,
    UniformBuffer<ub_data::RTTextureUniform>& rt_texture_uniform_data,
    UniformBuffer<ub_data::MaterialTable>& material_table
);

UniformBuffer<ub_data::MaterialTable> create_material_table(
    const std::vector<UniformBuffer<ub_data::Material>>& material_uniform_buffers
);

bool sync_material_table(
    UniformBuffer<ub_data::MaterialTable>& material_table,
    const std::vector<UniformBuffer<ub_data::Material>>& material_uniform_buffers
);

engine::DescriptorSet create_combined_textures_desc_set(
    const std::vector<const engine::Image*>& albedo_textures,
    const std::vector<const engine::Image*>& metallic_roughness_textures
);

void update_rt_uniform_buffers(
    UniformBuffer<ub_data::BLASOffsets>& offset_data,
    UniformBuffer<ub_data::RTTextureUniform>& rt_texture_uniform_data,
    UniformBuffer<ub_data::MaterialTable>& material_table,
    const std::vector<UniformBuffer<ub_data::Material>>& material_uniform_buffers
);

}

#endif // RACECAR_RAY_TRACING
