#if RACECAR_RAY_TRACING

#include "car_rt.hpp"

#include "../engine/descriptors.hpp"
#include "../engine/image.h"
#include "../gpu/create.hpp"

#include <algorithm>
#include <cstring>

namespace racecar {

void alloc_blases(
    const std::vector<const scene::Primitive*>& prims,
    const geometry::scene::Mesh& scene_mesh,
    ub_data::BLASOffsets* ret_blas_offsets
)
{
    gpu::Common& vulkan = gpu::Common::GetMut( );
    engine::State& engine = engine::State::GetMut( );
    if ( prims.size( ) > ub_data::MAX_RT_PRIMITIVES ) {
        throw Exception(
            "[Alloc BLASes] Scene has more primitives than the ray tracing lookup tables can "
            "address"
        );
    }

    int blas_count = 0;
    ub_data::BLASOffsets blas_offsets { };
    for ( const scene::Primitive* prim : prims ) {
        uint32_t max_idx = 0;
        for ( size_t x = 0; x < prim->ind_count; x++ ) {
            size_t offset_x = x + size_t( prim->ind_offset );
            uint32_t idx = scene_mesh.indices[offset_x];
            max_idx = glm::max( max_idx, idx );
        }
        gpu::rt::AccelerationStructure as;
        gpu::rt::alloc_blas(
            vulkan.device,
            vulkan.allocator,
            as,
            vulkan.ray_tracing_properties,
            {
                .vertex_buffer = scene_mesh.mesh_buffers.vertex_buffer.handle,
                .index_buffer = scene_mesh.mesh_buffers.index_buffer.handle,
                .max_vertex = max_idx,
                .index_count = uint32_t( prim == nullptr ? 0 : prim->ind_count ),
                .vertex_offset = uint32_t( prim == nullptr ? 0 : prim->vertex_offset ),
                .index_offset = uint32_t( prim == nullptr ? 0 : prim->ind_offset ),
                .vertex_stride = sizeof( geometry::scene::Vertex ),
            },
            vulkan.destructor_stack
        );
        engine.blas.push_back( as );

        blas_offsets.vertex_buffer_offset[blas_count] = uint32_t(
            prim == nullptr ? 0 : prim->vertex_offset
        );
        blas_offsets.index_buffer_offset[blas_count] = uint32_t(
            prim == nullptr ? 0 : prim->ind_offset
        );
        blas_offsets.material_id[blas_count] = uint32_t( prim == nullptr ? 0 : prim->material_id );

        blas_count++;
    }

    *ret_blas_offsets = blas_offsets;
}

void create_objects( std::vector<glm::mat4>& transforms, std::vector<gpu::rt::Object>& objects )
{
    engine::State& engine = engine::State::GetMut( );
    for ( size_t i = 0; i < engine.blas.size( ); i++ ) {
        auto& blas = engine.blas[i];
        objects.push_back( gpu::rt::Object { .blas = &blas, .transform = transforms[i] } );
    }
}

engine::DescriptorSet create_accel_structure_desc_set( )
{
    return engine::generate_descriptor_set(
        { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR },
        VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT
    );
}

void alloc_car_tlas( const std::vector<gpu::rt::Object>& objects )
{
    gpu::Common& vulkan = gpu::Common::GetMut( );
    engine::State& engine = engine::State::GetMut( );

    engine.tlas = std::vector<gpu::rt::AccelerationStructure>( engine.frame_overlap );

    for ( gpu::rt::AccelerationStructure& tlas : engine.tlas ) {
        gpu::rt::alloc_tlas(
            vulkan.device,
            vulkan.allocator,
            tlas,
            vulkan.ray_tracing_properties,
            objects,
            vulkan.destructor_stack
        );
    }
}

void build_car_blases( VkCommandBuffer& precompute_cmdbuf )
{
    engine::State& engine = engine::State::GetMut( );
    for ( gpu::rt::AccelerationStructure& blas : engine.blas ) {
        gpu::rt::build_blas( precompute_cmdbuf, blas );
    }
}

void build_car_tlas( VkCommandBuffer& precompute_cmdbuf )
{
    engine::State& engine = engine::State::GetMut( );
    for ( gpu::rt::AccelerationStructure& tlas : engine.tlas ) {
        gpu::rt::build_tlas( precompute_cmdbuf, tlas );
    }
}

void update_car_tlas(
    VkCommandBuffer cmd_buf,
    std::vector<gpu::rt::Object>& objects,
    const std::vector<const scene::Primitive*>& prims,
    const std::vector<UniformBuffer<ub_data::ModelMat>>& model_mat_uniform_buffers
)
{
    const gpu::Common& vulkan = gpu::Common::GetConst( );
    engine::State& engine = engine::State::GetMut( );

    for ( size_t i = 0; i < objects.size( ); ++i ) {
        objects[i].transform = model_mat_uniform_buffers[static_cast<size_t>( prims[i]->node_id )]
                                   .get_data( )
                                   .model_mat;
    }

    gpu::rt::AccelerationStructure& tlas = engine.tlas[engine.get_frame_index( )];

    gpu::rt::update_tlas_instances( vulkan.allocator, tlas, objects );
    gpu::rt::build_tlas( cmd_buf, tlas );
}

gpu::mem::AllocatedBuffer create_padded_vertex_data_buffer( geometry::scene::Mesh& scene_mesh )
{
    const engine::State& engine = engine::State::GetConst( );
    std::vector<ub_data::PaddedVertex> padded_vertex_data { };
    for ( geometry::scene::Vertex& v : scene_mesh.vertices ) {
        padded_vertex_data.push_back(
            { .position = v.position, .normal = v.normal, .tangent = v.tangent, .uv = v.uv }
        );
    }

    gpu::mem::AllocatedBuffer padded_vertex_data_buffer = gpu::mem::create_buffer(
        padded_vertex_data.size( ) * sizeof( ub_data::PaddedVertex ),
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VMA_MEMORY_USAGE_CPU_TO_GPU
    );

    gpu::mem::AllocatedBuffer staging = gpu::mem::create_buffer(
        padded_vertex_data.size( ) * sizeof( ub_data::PaddedVertex ),
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VMA_MEMORY_USAGE_CPU_ONLY
    );

    void* data = staging.info.pMappedData;
    std::memcpy(
        data,
        padded_vertex_data.data( ),
        padded_vertex_data.size( ) * sizeof( ub_data::PaddedVertex )
    );

    engine::immediate_submit( engine.immediate_submit, [&]( VkCommandBuffer cmd_buf ) {
        VkBufferCopy vertex_buf_copy = {
            .srcOffset = 0,
            .dstOffset = 0,
            .size = padded_vertex_data.size( ) * sizeof( ub_data::PaddedVertex ),
        };

        vkCmdCopyBuffer(
            cmd_buf,
            staging.handle,
            padded_vertex_data_buffer.handle,
            1,
            &vertex_buf_copy
        );
    } );

    return padded_vertex_data_buffer;
}

engine::DescriptorSet create_car_desc_set(
    geometry::scene::Mesh& scene_mesh,
    gpu::mem::AllocatedBuffer& padded_vertex_data_buffer,
    UniformBuffer<ub_data::BLASOffsets>& offset_data,
    engine::Image& lut_brdf,
    atmosphere::AtmosphereBaker& atms_baker,
    UniformBuffer<ub_data::RTTextureUniform>& rt_texture_uniform_data,
    UniformBuffer<ub_data::MaterialTable>& material_table
)
{
    engine::DescriptorSet car_descriptor_set = engine::generate_descriptor_set(
        {
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, // vertex_data
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, // index_data
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, // blas_offsets
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, // rt_texture_uniform,
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // BRDF_LUT
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // octahedral_sky_mips
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, // material_table
        },
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT
    );

    engine::update_descriptor_set_const_storage_buffer(
        car_descriptor_set,
        padded_vertex_data_buffer,
        0
    );

    engine::update_descriptor_set_const_storage_buffer(
        car_descriptor_set,
        scene_mesh.mesh_buffers.index_buffer,
        1
    );

    engine::update_descriptor_set_uniform( car_descriptor_set, offset_data, 2 );

    engine::update_descriptor_set_image(
        car_descriptor_set,
        lut_brdf,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        4
    );
    engine::update_descriptor_set_image(
        car_descriptor_set,
        atms_baker.octahedral_sky_mips,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        5
    );
    engine::update_descriptor_set_uniform( car_descriptor_set, rt_texture_uniform_data, 3 );
    engine::update_descriptor_set_uniform( car_descriptor_set, material_table, 6 );

    return car_descriptor_set;
}

engine::DescriptorSet create_combined_textures_desc_set(
    const std::vector<const engine::Image*>& albedo_textures,
    const std::vector<const engine::Image*>& metallic_roughness_textures
)
{
    engine::DescriptorSet combined_textures_desc_set = engine::generate_array_descriptor_set(
        {
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // albedo_textures array
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, // metallic_roughness_textures array
        },
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        uint32_t( albedo_textures.size( ) )
    );

    const uint32_t texture_array_count = uint32_t( albedo_textures.size( ) );

    engine::update_descriptor_set_image_array(
        combined_textures_desc_set,
        albedo_textures,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        0,
        texture_array_count
    );
    engine::update_descriptor_set_image_array(
        combined_textures_desc_set,
        metallic_roughness_textures,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        1,
        texture_array_count
    );

    return combined_textures_desc_set;
}

UniformBuffer<ub_data::MaterialTable> create_material_table(
    const std::vector<UniformBuffer<ub_data::Material>>& material_uniform_buffers
)
{
    const engine::State& engine = engine::State::GetConst( );

    if ( material_uniform_buffers.size( ) > ub_data::MAX_MATERIALS ) {
        throw Exception(
            "[Create Material Table] Scene has more materials than the table can "
            "hold; raise MAX_MATERIALS"
        );
    }

    UniformBuffer<ub_data::MaterialTable>
        material_table = create_uniform_buffer<ub_data::MaterialTable>( { }, engine.frame_overlap );

    sync_material_table( material_table, material_uniform_buffers );
    material_table.update_all( );

    return material_table;
}

bool sync_material_table(
    UniformBuffer<ub_data::MaterialTable>& material_table,
    const std::vector<UniformBuffer<ub_data::Material>>& material_uniform_buffers
)
{
    ub_data::MaterialTable table = material_table.get_data( );

    const size_t count = std::min( material_uniform_buffers.size( ), ub_data::MAX_MATERIALS );

    bool changed = false;
    for ( size_t i = 0; i < count; ++i ) {
        const ub_data::Material material = material_uniform_buffers[i].get_data( );

        if ( std::memcmp( &table.materials[i], &material, sizeof( ub_data::Material ) ) != 0 ) {
            table.materials[i] = material;
            changed = true;
        }
    }

    if ( changed ) {
        material_table.set_data( table );
    }

    return changed;
}

void update_rt_uniform_buffers(
    UniformBuffer<ub_data::BLASOffsets>& offset_data,
    UniformBuffer<ub_data::RTTextureUniform>& rt_texture_uniform_data,
    UniformBuffer<ub_data::MaterialTable>& material_table,
    const std::vector<UniformBuffer<ub_data::Material>>& material_uniform_buffers
)
{
    const engine::State& engine = engine::State::GetConst( );

    sync_material_table( material_table, material_uniform_buffers );

    offset_data.update( engine.get_frame_index( ) );
    rt_texture_uniform_data.update( engine.get_frame_index( ) );
    material_table.update( engine.get_frame_index( ) );
}

}

#endif // RACECAR_RAY_TRACING
