#include "scene.hpp"

#include "../engine/image.h"
#include "../log.hpp"

#include <SDL3/SDL.h>
#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#define GLM_ENABLE_EXPERIMENTAL // Needed for quaternion.hpp
#include <glm/gtx/quaternion.hpp>
#include <stb_image.h>
#define TINYGLTF_IMPLEMENTATION
#include <tiny_gltf.h>

#include <filesystem>

namespace racecar::scene {

static inline glm::vec3 double_array_to_vec3( const std::vector<double>& arr )
{
    return glm::vec3( arr[0], arr[1], arr[2] );
}

// These are all the image formats currently supported. If more formats are required, also add to
// gpu::utility::bytes_from_format
VkFormat get_vk_format( int bits_per_channel, int num_channels, ColorSpace color_space )
{
    if ( bits_per_channel == 32 ) {
        // Assume floating point formats for 32 bits per channel
        switch ( num_channels ) {
        case 4:
            return VK_FORMAT_R32G32B32A32_SFLOAT;
        default:
            log::warn(
                "[Scene] Texture loading: Unsupported 32-bit channel count: {}",
                num_channels
            );
        }
    } else if ( bits_per_channel == 8 ) {
        switch ( num_channels ) {
        case 1:
            return VK_FORMAT_R8_UNORM;
        case 3:
            if ( color_space == ColorSpace::SRGB ) {
                return VK_FORMAT_R8G8B8_SRGB;
            }
            return VK_FORMAT_R8G8B8_UNORM;
        case 4:
            if ( color_space == ColorSpace::SRGB ) {
                return VK_FORMAT_R8G8B8A8_SRGB;
            }
            return VK_FORMAT_R8G8B8A8_UNORM;
        default:
            log::warn(
                "[Scene] Texture loading: Unsupported 8-bit channel count: {}",
                num_channels
            );
        }
    }

    log::warn(
        "[Scene] Texture loading: Unknown texture format. Returning "
        "VK_FORMAT_R8G8B8A8_UNORM as default"
    );
    return VK_FORMAT_R8G8B8A8_UNORM;
}

void load_gltf(
    std::filesystem::path file_path,
    Scene& scene,
    std::vector<geometry::scene::Vertex>& out_global_vertices,
    std::vector<uint32_t>& out_global_indices
)
{
    if ( !std::filesystem::exists( file_path ) ) {
        throw Exception(
            "[Scene] File \"{}\" does not exist",
            std::filesystem::absolute( file_path ).string( )
        );
    }

    std::string ext = file_path.extension( ).string( );

    if ( ext != ".gltf" && ext != ".glb" ) {
        throw Exception( "[Scene] Invalid file extension loaded: {}", ext );
    }

    tinygltf::Model model;
    tinygltf::TinyGLTF loader;
    std::string err;
    std::string warn;

    bool has_loaded_successfully = false;
    // Binary files
    if ( ext == ".glb" ) {
        has_loaded_successfully = loader.LoadBinaryFromFile(
            &model,
            &err,
            &warn,
            file_path.string( )
        );
    } else { // ASCII files
        has_loaded_successfully = loader.LoadASCIIFromFile(
            &model,
            &err,
            &warn,
            file_path.string( )
        );
    }

    // Check for errors and warnings
    if ( !warn.empty( ) ) {
        log::warn( "[Scene] GLTF load: {}", warn.c_str( ) );
    }

    if ( !err.empty( ) ) {
        log::error( "[Scene] GLTF load: {}", err.c_str( ) );
    }

    if ( !has_loaded_successfully ) {
        throw Exception( "[Scene] An error occurred while loading the scene" );
    }

    auto global_texture_index = []( int idx ) -> std::optional<int> {
        if ( idx == -1 ) {
            return std::nullopt;
        }
        return idx;
    };

    // Reserve vector sizes - low hanging fruit optimization tests
    {
        scene.materials.reserve( model.materials.size( ) );
        scene.textures.reserve( model.textures.size( ) );
        scene.nodes.reserve( model.nodes.size( ) );
    }

    for ( const tinygltf::Material& loaded_mat : model.materials ) {
        Material new_mat = { };

        new_mat.base_color = double_array_to_vec3(
            loaded_mat.pbrMetallicRoughness.baseColorFactor
        );
        new_mat.base_color_texture_index = global_texture_index(
            loaded_mat.pbrMetallicRoughness.baseColorTexture.index
        );
        new_mat.alpha = static_cast<float>( loaded_mat.pbrMetallicRoughness.baseColorFactor[3] );

        new_mat.metallic = static_cast<float>( loaded_mat.pbrMetallicRoughness.metallicFactor );
        new_mat.roughness = static_cast<float>( loaded_mat.pbrMetallicRoughness.roughnessFactor );
        new_mat.metallic_roughness_texture_index = global_texture_index(
            loaded_mat.pbrMetallicRoughness.metallicRoughnessTexture.index
        );

        if ( loaded_mat.extensions.count( "KHR_materials_specular" ) != 0 ) {
            auto specular = loaded_mat.extensions.find( "KHR_materials_specular" )->second;
            new_mat.specular = static_cast<float>(
                specular.Get( "specularFactor" ).GetNumberAsDouble( )
            );
            // newMat.specularTint = specular.Get("specularColorFactor")
        }
        if ( loaded_mat.extensions.count( "KHR_materials_ior" ) != 0 ) {
            new_mat.ior = static_cast<float>( loaded_mat.extensions.find( "KHR_materials_ior" )
                                                  ->second.Get( "ior" )
                                                  .GetNumberAsDouble( ) );
        }

        if ( loaded_mat.extensions.count( "KHR_materials_clearcoat" ) ) {
            new_mat.clearcoat = static_cast<float>( loaded_mat.extensions
                                                        .find( "KHR_materials_clearcoat" )
                                                        ->second.Get( "clearcoatFactor" )
                                                        .GetNumberAsDouble( ) );
            new_mat.clearcoat_roughness = static_cast<float>(
                loaded_mat.extensions.find( "KHR_materials_clearcoat" )
                    ->second.Get( "clearcoatRoughnessFactor" )
                    .GetNumberAsDouble( )
            );
        }

        if ( loaded_mat.extensions.count( "KHR_materials_sheen" ) ) {
            auto sheen = loaded_mat.extensions.find( "KHR_materials_sheen" )->second;
            new_mat.sheen_weight = 1.f;

            const tinygltf::Value& color_factor = sheen.Get( "sheenColorFactor" );

            if ( color_factor.IsArray( ) && color_factor.Size( ) == 3 ) {
                new_mat.sheen_tint = glm::vec3(
                    color_factor.Get( 0 ).GetNumberAsDouble( ),
                    color_factor.Get( 1 ).GetNumberAsDouble( ),
                    color_factor.Get( 2 ).GetNumberAsDouble( )
                );
            }
            new_mat.sheen_roughness = static_cast<float>(
                sheen.Get( "sheenRoughnessFactor" ).GetNumberAsDouble( )
            );
        }

        if ( loaded_mat.extensions.count( "KHR_materials_transmission" ) ) {
            new_mat.transmission = static_cast<float>( loaded_mat.extensions
                                                           .find( "KHR_materials_transmission" )
                                                           ->second.Get( "transmissionFactor" )
                                                           .GetNumberAsDouble( ) );
        }

        new_mat.emissive = double_array_to_vec3( loaded_mat.emissiveFactor );
        if ( loaded_mat.extensions.count( "KHR_materials_emissive_strength" ) ) {
            new_mat.emissive *= loaded_mat.extensions.find( "KHR_materials_emissive_strength" )
                                    ->second.Get( "emissiveStrength" )
                                    .GetNumberAsDouble( );
        }
        new_mat.emmisive_texture_index = global_texture_index( loaded_mat.emissiveTexture.index );

        new_mat.normal_texture_index = global_texture_index( loaded_mat.normalTexture.index );
        new_mat.normal_texture_weight = static_cast<int>( loaded_mat.normalTexture.scale );
        new_mat.occulusion_texture_index = global_texture_index(
            loaded_mat.occlusionTexture.index
        );

        new_mat.double_sided = loaded_mat.doubleSided;
        new_mat.unlit = false;

        scene.materials.push_back( new_mat );
    }

    // Textures & Load onto GPU
    for ( const tinygltf::Texture& loaded_tex : model.textures ) {
        Texture new_tex;
        const tinygltf::Image& loaded_img = model.images[size_t( loaded_tex.source )];

        new_tex.width = loaded_img.width;
        new_tex.height = loaded_img.height;
        new_tex.bits_per_channel = loaded_img.bits;
        new_tex.num_channels = loaded_img.component;
        scene.textures.push_back( std::move( new_tex ) );
    }

    // Mark albedo and emission as SRGB.
    for ( const Material& mat : scene.materials ) {
        if ( mat.base_color_texture_index.has_value( ) ) {
            scene.textures[size_t( mat.base_color_texture_index.value( ) )]
                .color_space = ColorSpace::SRGB;
        }
        if ( mat.emmisive_texture_index.has_value( ) ) {
            scene.textures[size_t( mat.emmisive_texture_index.value( ) )]
                .color_space = ColorSpace::SRGB;
        }
    }

    // Upload textures to the GPU
    for ( size_t i = 0; i < model.textures.size( ); i++ ) {
        Texture& texture = scene.textures[i];
        const tinygltf::Texture& loaded_tex = model.textures[i];
        const tinygltf::Image& loaded_img = model.images[size_t( loaded_tex.source )];

        VkFormat image_format = get_vk_format(
            texture.bits_per_channel,
            texture.num_channels,
            texture.color_space
        );

        texture.data = std::make_unique<engine::Image>( engine::create_image_from_data(
            const_cast<void*>( static_cast<const void*>( loaded_img.image.data( ) ) ),
            { static_cast<uint32_t>( texture.width ), static_cast<uint32_t>( texture.height ), 1 },
            image_format,
            VK_IMAGE_TYPE_2D,
            VK_IMAGE_USAGE_SAMPLED_BIT,
            false
        ) );
        if ( !texture.data ) {
            log::error( "[Scene] GLTF loading: Failed to load texture onto the GPU" );
        }
    }

    int default_material_id = -1;
    // Used for pairing children and parents in the scene graph
    std::vector<std::vector<int>> children_lists;
    children_lists.reserve( model.nodes.size( ) );

    // Load Nodes
    for ( size_t node_idx = 0; node_idx < model.nodes.size( ); node_idx++ ) {
        const tinygltf::Node& loaded_node = model.nodes[node_idx];
        std::unique_ptr<Node> new_node = std::make_unique<Node>( );

        // save relavant nodes for demo
        if ( loaded_node.name == "car_root" ) {
            scene.demo_scene_nodes.car_parent_id = node_idx;
        } else if ( loaded_node.name == "wheel_front_left" ) {
            scene.demo_scene_nodes.wheel_front_left_id = node_idx;
        } else if ( loaded_node.name == "wheel_front_right" ) {
            scene.demo_scene_nodes.wheel_front_right_id = node_idx;
        } else if ( loaded_node.name == "wheel_back_left" ) {
            scene.demo_scene_nodes.wheel_back_left_id = node_idx;
        } else if ( loaded_node.name == "wheel_back_right" ) {
            scene.demo_scene_nodes.wheel_back_right_id = node_idx;
        }

        new_node->id = node_idx;
        // Get node transform
        if ( loaded_node.matrix.size( ) ) {
            std::vector<double> mat = loaded_node.matrix;
            new_node->transform = glm::mat4(
                mat[0],
                mat[1],
                mat[2],
                mat[3],
                mat[4],
                mat[5],
                mat[6],
                mat[7],
                mat[8],
                mat[9],
                mat[10],
                mat[11],
                mat[12],
                mat[13],
                mat[14],
                mat[15]
            );
        } else {
            // Attempt to recover from individual transforms

            glm::vec3 translation = glm::vec3( 0.f );
            glm::quat rotation = glm::quat( );
            glm::vec3 scale = glm::vec3( 1.f );

            if ( loaded_node.translation.size( ) ) {
                translation = glm::vec3(
                    loaded_node.translation[0],
                    loaded_node.translation[1],
                    loaded_node.translation[2]
                );
            }
            if ( loaded_node.rotation.size( ) ) {
                // GLM's quat expects WXYZ order, but GLTF uses XYZW order
                rotation = glm::quat(
                    static_cast<float>( loaded_node.rotation[3] ),
                    static_cast<float>( loaded_node.rotation[0] ),
                    static_cast<float>( loaded_node.rotation[1] ),
                    static_cast<float>( loaded_node.rotation[2] )
                );
            }
            if ( loaded_node.scale.size( ) ) {
                scale = glm::vec3(
                    loaded_node.scale[0],
                    loaded_node.scale[1],
                    loaded_node.scale[2]
                );
            }

            // Combine translate, rotation, and scale
            // Build transform: translate * rotate * scale
            new_node->transform = glm::translate( glm::mat4( 1.0f ), translation ) *
                glm::mat4_cast( rotation ) * glm::scale( glm::mat4( 1.0f ), scale );
        }

        new_node->inv_transform = glm::inverse( new_node->transform );
        new_node->inv_transpose = glm::inverseTranspose( new_node->transform );

        children_lists.push_back( loaded_node.children );

        // Load the mesh or camera of the node. Potential optimization: Right now we are
        // creating a new mesh on every node. In the case where meshes are instanced, we will
        // created Mesh structs with the same data. We could use a lookup set to resolve this in
        // the future.
        if ( loaded_node.mesh != -1 ) {
            new_node->mesh = std::make_unique<Mesh>( );
            const tinygltf::Mesh&
                loaded_mesh = model.meshes[static_cast<size_t>( loaded_node.mesh )];

            // Load primitives
            for ( const tinygltf::Primitive& loaded_prim : loaded_mesh.primitives ) {
                Primitive new_prim;
                new_prim.node_id = static_cast<int>( node_idx );
                new_prim.material_id = loaded_prim.material;
                if ( new_prim.material_id == -1 ) {
                    // Creates a default, white material if a prim is not assigned a material in
                    // the gltf file
                    if ( default_material_id == -1 ) {
                        Material default_material = Material( );
                        default_material_id = static_cast<int>( scene.materials.size( ) );
                        scene.materials.push_back( default_material );
                    }
                    new_prim.material_id = default_material_id;
                }
                if ( loaded_prim.mode != 4 ) {
                    log::warn(
                        "[Scene] GLTF Loading: Mesh detected that uses a mode other than "
                        "TRIANGLES. This is "
                        "currently unsupported."
                    );
                }

                std::vector<glm::vec3> pos;
                std::vector<glm::vec3> nor;
                std::vector<glm::vec2> uv;

                if ( loaded_prim.attributes.count( "POSITION" ) > 0 ) {
                    int accessor_id = loaded_prim.attributes.at( "POSITION" );
                    const tinygltf::Accessor&
                        accessor = model.accessors[static_cast<size_t>( accessor_id )];
                    int buffer_view_id = accessor.bufferView;
                    if ( accessor.componentType != TINYGLTF_COMPONENT_TYPE_FLOAT ) {
                        log::warn(
                            "[Scene] GLTF Loading: Expected all vertex attributes to be float "
                            "- "
                            "unsupported "
                            "component type detected"
                        );
                    }
                    if ( accessor.type != TINYGLTF_TYPE_VEC3 ) {
                        log::warn(
                            "[Scene] GLTF Loading: Expected all positions to be in vec3 - "
                            "unsupported type "
                            "detected"
                        );
                    }

                    const tinygltf::BufferView&
                        buffer_view = model.bufferViews[static_cast<size_t>( buffer_view_id )];
                    size_t length = accessor.count;
                    size_t byte_offset = buffer_view.byteOffset + accessor.byteOffset;
                    size_t byte_length = accessor.count * 3 * sizeof( float ); // vec3f

                    size_t buffer_id = size_t( buffer_view.buffer );
                    const tinygltf::Buffer& buffer = model.buffers[buffer_id];

                    pos.resize( length );
                    std::memcpy( pos.data( ), buffer.data.data( ) + byte_offset, byte_length );
                }

                if ( loaded_prim.attributes.count( "NORMAL" ) > 0 ) {
                    int accessor_id = loaded_prim.attributes.at( "NORMAL" );
                    const tinygltf::Accessor&
                        accessor = model.accessors[static_cast<size_t>( accessor_id )];
                    int buffer_view_id = accessor.bufferView;
                    if ( accessor.componentType != TINYGLTF_COMPONENT_TYPE_FLOAT ) {
                        log::warn(
                            "[Scene] GLTF Loading: Expected all vertex attributes to be float "
                            "- "
                            "unsupported "
                            "component type detected"
                        );
                    }
                    if ( accessor.type != TINYGLTF_TYPE_VEC3 ) {
                        log::warn(
                            "[Scene] GLTF Loading: Expected all normals to be in vec3 - "
                            "unsupported type "
                            "detected"
                        );
                    }

                    const tinygltf::BufferView&
                        buffer_view = model.bufferViews[static_cast<size_t>( buffer_view_id )];
                    size_t length = accessor.count;
                    size_t byte_offset = buffer_view.byteOffset + accessor.byteOffset;
                    size_t byte_length = accessor.count * 3 * sizeof( float ); // vec3f

                    size_t buffer_id = size_t( buffer_view.buffer );
                    const tinygltf::Buffer& buffer = model.buffers[buffer_id];

                    nor.resize( length );
                    std::memcpy( nor.data( ), buffer.data.data( ) + byte_offset, byte_length );
                }

                // Currently only accepting one uv coordinate per primative.
                if ( loaded_prim.attributes.count( "TEXCOORD_0" ) > 0 ) {
                    int accessor_id = loaded_prim.attributes.at( "TEXCOORD_0" );
                    const tinygltf::Accessor&
                        accessor = model.accessors[static_cast<size_t>( accessor_id )];
                    int buffer_view_id = accessor.bufferView;
                    if ( accessor.componentType != TINYGLTF_COMPONENT_TYPE_FLOAT ) {
                        log::warn(
                            "[Scene] GLTF Loading: Expected all vertex attributes to be float "
                            "- "
                            "unsupported "
                            "component type detected"
                        );
                    }
                    if ( accessor.type != TINYGLTF_TYPE_VEC2 ) {
                        log::warn(
                            "[Scene] GLTF Loading: Expected all uvs to be in vec2 - "
                            "unsupported "
                            "type "
                            "detected"
                        );
                    }

                    const tinygltf::BufferView&
                        buffer_view = model.bufferViews[static_cast<size_t>( buffer_view_id )];
                    size_t length = accessor.count;
                    size_t byte_offset = buffer_view.byteOffset + accessor.byteOffset;
                    size_t byte_length = accessor.count * 2 * sizeof( float ); // vec2f

                    size_t buffer_id = size_t( buffer_view.buffer );
                    const tinygltf::Buffer& buffer = model.buffers[buffer_id];

                    uv.resize( length );
                    std::memcpy( uv.data( ), buffer.data.data( ) + byte_offset, byte_length );
                }

                // Assume position data always exists
                if ( ( pos.size( ) != nor.size( ) && nor.size( ) != 0 ) ||
                     ( pos.size( ) != uv.size( ) && uv.size( ) != 0 ) ) {
                    log::warn(
                        "[Scene] GLTF Loading: nonzero nor or uv count does not match up "
                        "with pos count"
                    );
                }

                new_prim.vertex_offset = static_cast<int>( out_global_vertices.size( ) );

                for ( size_t i = 0; i < pos.size( ); ++i ) {
                    geometry::scene::Vertex new_vertex;
                    new_vertex.position = pos[i];
                    if ( i < nor.size( ) ) {
                        new_vertex.normal = nor[i];
                    } else {
                        new_vertex.normal = glm::vec3( 0, 0, 1 );
                    }

                    if ( i < uv.size( ) ) {
                        new_vertex.uv = uv[i];
                    } else {
                        new_vertex.uv = glm::vec2( 0.5, 0.5 );
                    }

                    out_global_vertices.push_back( new_vertex );
                }

                if ( loaded_prim.indices != -1 ) {
                    int accessor_id = loaded_prim.indices;
                    const tinygltf::Accessor&
                        accessor = model.accessors[static_cast<size_t>( accessor_id )];
                    int buffer_view_id = accessor.bufferView;

                    if ( accessor.type != TINYGLTF_TYPE_SCALAR ) {
                        log::warn(
                            "[Scene] GLTF Loading: Expected all indices to be scalars - "
                            "unsupported type "
                            "detected"
                        );
                    }

                    const tinygltf::BufferView&
                        buffer_view = model.bufferViews[static_cast<size_t>( buffer_view_id )];
                    new_prim.ind_offset = static_cast<int>( out_global_indices.size( ) );
                    new_prim.ind_count = accessor.count;
                    size_t byte_offset = buffer_view.byteOffset + accessor.byteOffset;

                    size_t buffer_id = size_t( buffer_view.buffer );
                    const tinygltf::Buffer& buffer = model.buffers[buffer_id];

                    if ( accessor.componentType == TINYGLTF_PARAMETER_TYPE_UNSIGNED_SHORT ) {
                        size_t byte_length = accessor.count * sizeof( uint16_t );
                        std::vector<uint16_t> ind( new_prim.ind_count );

                        std::memcpy( ind.data( ), buffer.data.data( ) + byte_offset, byte_length );

                        for ( uint16_t index : ind ) {
                            out_global_indices.push_back( static_cast<uint32_t>( index ) );
                        }
                    } else if ( accessor.componentType == TINYGLTF_PARAMETER_TYPE_UNSIGNED_INT ) {
                        size_t byte_length = accessor.count * sizeof( uint32_t );
                        std::vector<uint32_t> ind( new_prim.ind_count );
                        std::memcpy( ind.data( ), buffer.data.data( ) + byte_offset, byte_length );
                        out_global_indices
                            .insert( out_global_indices.end( ), ind.begin( ), ind.end( ) );
                    } else {
                        log::warn(
                            "[Scene] GLTF Loading: Expected all indices to either be a "
                            "unsigned "
                            "short or an "
                            "unsigned int - unsupported component type detected"
                        );
                    }
                } else { // If there are no indices, assume position vector will lay out all
                         // triangles
                    new_prim.is_indexed = false;
                    for ( size_t i = 0; i < pos.size( ); i++ ) {
                        out_global_indices.push_back( static_cast<unsigned int>( i ) );
                    }
                }

                new_node->mesh.value( )->primitives.push_back( new_prim );
            }
        } else {
            new_node->mesh = std::nullopt;
        }

        scene.nodes.push_back( std::move( new_node ) );
    }

    // Assumes scene.nodes order is the same as the indices in the GLTF. Will probably break if
    // this function is multithreaded.
    for ( size_t i = 0; i < scene.nodes.size( ); i++ ) {
        std::unique_ptr<Node>& node = scene.nodes[i];
        const std::vector<int>& children = children_lists[i];
        for ( int child : children ) {
            std::unique_ptr<Node>& child_node = scene.nodes[static_cast<size_t>( child )];
            child_node->parent = node.get( );
            node->children.push_back( child_node.get( ) );
        }
    }

    // setting some constants. this should probably be cleaned up later
    scene.demo_scene_nodes
        .back_axle_local_z = get_position_in_scene(
                                 scene,
                                 scene.demo_scene_nodes.wheel_back_left_id.value( )
    )
                                 .z;
    scene.demo_scene_nodes
        .front_axle_local_z = get_position_in_scene(
                                  scene,
                                  scene.demo_scene_nodes.wheel_front_left_id.value( )
    )
                                  .z;
}

bool load_hdri( std::string file_path, Scene& scene )
{
    int x = 0, y = 0, channels = 0;
    float* hdriData = stbi_loadf( file_path.c_str( ), &x, &y, &channels, 4 );

    if ( x == 0 || y == 0 ) {
        log::error( "[Scene] Failed to load HDRI: {}", stbi_failure_reason( ) );
        return false;
    }

    Texture hdri;
    hdri.width = x;
    hdri.height = y;
    hdri.bits_per_channel = 32; // via stbi_loadf
    hdri.num_channels = 4; // via stbi_loadf

    VkFormat image_format = get_vk_format(
        hdri.bits_per_channel,
        hdri.num_channels,
        ColorSpace::SFLOAT
    );
    hdri.data = std::make_unique<engine::Image>( engine::create_image_from_data(
        static_cast<void*>( hdriData ),
        { static_cast<uint32_t>( hdri.width ), static_cast<uint32_t>( hdri.height ), 1 },
        image_format,
        VK_IMAGE_TYPE_2D,
        VK_IMAGE_USAGE_SAMPLED_BIT,
        false
    ) );

    scene.textures.push_back( std::move( hdri ) );
    scene.hdri_index = scene.textures.size( ) - 1;
    return true;
}

void set_transform( Scene& scene, size_t node_id, glm::mat4 transform )
{
    scene.nodes[node_id]->transform = transform;
    scene.nodes[node_id]->inv_transform = glm::inverse( scene.nodes[node_id]->transform );
    scene.nodes[node_id]->inv_transpose = glm::inverseTranspose( scene.nodes[node_id]->transform );
}

void mul_transform( Scene& scene, size_t node_id, glm::mat4 transform )
{
    scene.nodes[node_id]->transform = transform * scene.nodes[node_id]->transform;
    scene.nodes[node_id]->inv_transform = glm::inverse( scene.nodes[node_id]->transform );
    scene.nodes[node_id]->inv_transpose = glm::inverseTranspose( scene.nodes[node_id]->transform );
}

void update_model_mat_buffer_node(
    const Scene& scene,
    std::vector<UniformBuffer<ub_data::ModelMat>>& model_mat_uniform_buffers,
    const glm::mat4& parent_transform,
    Node* node
)
{
    UniformBuffer<ub_data::ModelMat>& model_mat_buffer = model_mat_uniform_buffers[node->id];
    ub_data::ModelMat data = model_mat_buffer.get_data( );

    data.prev_model_mat = data.model_mat;
    data.model_mat = parent_transform * node->transform;
    data.inv_model_mat = glm::inverse( data.model_mat );

    model_mat_buffer.set_data( data );
    model_mat_buffer.update( engine::State::GetConst( ).get_frame_index( ) );

    for ( Node* child : node->children ) {
        update_model_mat_buffer_node( scene, model_mat_uniform_buffers, data.model_mat, child );
    }
}

void update_model_mat_buffers(
    const Scene& scene, std::vector<UniformBuffer<ub_data::ModelMat>>& model_mat_uniform_buffers
)
{
    glm::mat4 identity = glm::identity<glm::mat4>( );
    for ( const auto& node : scene.nodes ) {
        if ( node->parent == nullptr ) {
            update_model_mat_buffer_node( scene, model_mat_uniform_buffers, identity, node.get( ) );
        }
    }
}

glm::vec3 get_position_in_scene( const Scene& scene, size_t node_idx )
{
    glm::mat4 transform = glm::identity<glm::mat4>( );

    size_t idx = node_idx;

    // we need to fix the nodes to be necessary
    while ( idx != scene.demo_scene_nodes.car_parent_id.value( ) ) {
        transform = scene.nodes[idx]->transform * transform;
        idx = scene.nodes[idx]->parent->id;
    }

    return glm::vec3( transform * glm::vec4( 0.0, 0.0, 0.0, 1.0 ) );
}

} // namespace racecar::scene
