#include "car_animation.hpp"

#include "../scene/scene.hpp"
#include "../settings.h"
#include "../terrain/terrain_procedural.h"
#include "car_assets.hpp"
#include "terrain/terrain.hpp"

#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>

#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <unordered_map>

namespace racecar {

// clang-format off
const std::unordered_map<std::string, std::array<glm::vec2, 2>> wheel_centers = {
    { "../assets/bugatti.glb",                  { glm::vec2( -0.658391, -2.35642 ), glm::vec2( -0.667301,2.57912 ) } },
    { "../assets/mclaren.glb",                  { glm::vec2( -0.452689, -1.66372 ), glm::vec2( -0.452689,2.13727 ) } },
    { "../assets/porsche.glb",                  { glm::vec2( 0.0, 0.0 ), glm::vec2( 0.0, 0.0 ) } },
    { "../assets/ferrari.glb",                  { glm::vec2( -0.358881, -1.47297 ), glm::vec2( -0.358822,2.10473 ) } },
    { "../assets/lamborghini_sesto.glb",        { glm::vec2( -0.309112, -1.28    ), glm::vec2( -0.317127,1.27501 ) } },
    { "../assets/mclaren_f1.glb",               { glm::vec2( -0.470348, -2.05553 ), glm::vec2( -0.510266,2.74863 ) } }
};

const std::unordered_map<std::string, float> wheel_radii = {
    { "../assets/bugatti.glb",           1.28f  },
    { "../assets/mclaren.glb",           0.997f },
    { "../assets/porsche.glb",           1.32f  },
    { "../assets/ferrari.glb",           0.715f },
    { "../assets/lamborghini_sesto.glb", 0.649f },
    { "../assets/mclaren_f1.glb",        1.07f  }
};
// clang-format on

// this is awful
namespace {

std::optional<glm::vec2> unlocked_camera_prev_world_position;
std::optional<glm::mat4> car_root_base_transform;
std::optional<float> racing_camera_yaw;

const float RACING_CAMERA_RADIUS = 16.0f;
const float RACING_CAMERA_ZENITH = glm::radians( 25.0f );
const float RACING_CAMERA_FOLLOW_DISTANCE = 25.0f;
const float RACING_CAMERA_MAX_FOLLOW_RATE = 0.5f;

void apply_racing_camera( camera::OrbitCamera& camera, glm::vec3 car_position )
{
    const engine::State& engine = engine::State::GetConst( );
    const float car_yaw = engine.gamestate.yaw;
    const float yaw_offset = std::remainder(
        car_yaw - racing_camera_yaw.value_or( car_yaw ),
        glm::two_pi<float>( )
    );
    const float follow_rate = glm::min(
        engine.gamestate.speed / RACING_CAMERA_FOLLOW_DISTANCE,
        RACING_CAMERA_MAX_FOLLOW_RATE
    );
    const float follow = 1.0f - std::exp( -follow_rate * static_cast<float>( engine.delta ) );
    racing_camera_yaw = car_yaw - yaw_offset * ( 1.0f - follow );

    camera.center = car_position;
    camera.radius = RACING_CAMERA_RADIUS;
    camera.zenith = RACING_CAMERA_ZENITH;
    camera.azimuth = 0.f;
    camera::rotate_azimuth(
        camera,
        std::atan2(
            -std::cos( racing_camera_yaw.value( ) ),
            -std::sin( racing_camera_yaw.value( ) )
        )
    );
}

glm::mat4 compute_terrain_tilt( const scene::Scene& scene )
{
    const scene::DemoSceneNodes& nodes = scene.demo_scene_nodes;

    const GameState& gamestate = engine::State::GetConst( ).gamestate;
    const float road_width = RuntimeSettings::GetFloat( RacecarSettings::TERRAIN_ROAD_WIDTH );
    const float blend_width = RuntimeSettings::GetFloat( RacecarSettings::TERRAIN_BLEND_WIDTH );

    const glm::vec2 heading = glm::vec2( glm::sin( gamestate.yaw ), glm::cos( gamestate.yaw ) );
    const glm::vec2 lateral = glm::vec2( glm::cos( gamestate.yaw ), -glm::sin( gamestate.yaw ) );

    const auto contact = [&]( std::optional<size_t> wheel_id ) {
        const glm::vec3 local = scene::get_position_in_scene( scene, wheel_id.value( ) );
        const glm::vec2 world_xz = gamestate.world_position + local.x * lateral + local.z * heading;
        return glm::vec3(
            local.x,
            geometry::terrain_height(
                world_xz,
                gamestate.spline_positions,
                road_width,
                blend_width
            ),
            local.z
        );
    };

    const glm::vec3 front_left = contact( nodes.wheel_front_left_id );
    const glm::vec3 front_right = contact( nodes.wheel_front_right_id );
    const glm::vec3 back_left = contact( nodes.wheel_back_left_id );
    const glm::vec3 back_right = contact( nodes.wheel_back_right_id );

    const glm::vec3 forward = glm::normalize(
        0.5f * ( front_left + front_right ) - 0.5f * ( back_left + back_right )
    );

    glm::vec3 side = 0.5f * ( front_right + back_right ) - 0.5f * ( front_left + back_left );
    if ( side.x < 0.0f ) {
        side = -side;
    }

    const glm::vec3 up = glm::normalize( glm::cross( forward, glm::normalize( side ) ) );
    side = glm::cross( up, forward );

    const glm::mat4 rotation = glm::mat4(
        glm::vec4( side, 0.0f ),
        glm::vec4( up, 0.0f ),
        glm::vec4( forward, 0.0f ),
        glm::vec4( 0.0f, 0.0f, 0.0f, 1.0f )
    );

    const glm::vec3 centroid = 0.25f * ( front_left + front_right + back_left + back_right );

    return glm::translate( glm::identity<glm::mat4>( ), centroid ) * rotation *
        glm::translate( glm::identity<glm::mat4>( ), -glm::vec3( centroid.x, 0.0f, centroid.z ) );
}

}

bool racing_camera_active( const gui::Gui& gui )
{
    return gui.demo.enable_racing_camera && !gui.demo.enable_unlocked_camera;
}

void apply_demo_camera_motion(
    camera::OrbitCamera& camera,
    const gui::Gui& gui,
    const scene::Scene& scene,
    const std::vector<UniformBuffer<ub_data::ModelMat>>& model_mat_uniform_buffers,
    const volumetric::Volumetric& volumetric
)
{
    std::optional<glm::vec3> car_position;
    if ( scene.demo_scene_nodes.car_parent_id.has_value( ) ) {
        car_position = glm::vec3( model_mat_uniform_buffers
                                      .at( scene.demo_scene_nodes.car_parent_id.value( ) )
                                      .get_data( )
                                      .model_mat[3] );
    }

    if ( gui.demo.enable_unlocked_camera ) {
        const engine::State& engine = engine::State::GetConst( );
        const glm::vec2 world_position = engine.gamestate.world_position;
        const glm::vec2 travel = world_position -
            unlocked_camera_prev_world_position.value_or( world_position );
        unlocked_camera_prev_world_position = world_position;

        const glm::vec3 eye = camera::calculate_eye_position( camera ) -
            glm::vec3( travel.x, 0.f, travel.y );

        if ( car_position.has_value( ) ) {
            camera.center = car_position.value( );
        }
        camera::set_eye_position( camera, eye );
        return;
    }

    unlocked_camera_prev_world_position.reset( );

    if ( car_position.has_value( ) && racing_camera_active( gui ) ) {
        apply_racing_camera( camera, car_position.value( ) );
    } else {
        racing_camera_yaw.reset( );
    }

    camera.center.y += gui.demo.bumpiness *
        static_cast<float>( sin( volumetric.uniform_buffer.get_data( ).cloud_offset_x * 6000.0 ) );
}

void update_car_transform(
    gui::Gui& gui,
    scene::Scene& scene,
    [[maybe_unused]] std::vector<UniformBuffer<ub_data::ModelMat>>& model_mat_uniform_buffers,
    const volumetric::Volumetric& volumetric,
    [[maybe_unused]] std::vector<bool>& discovered
)
{
    if ( !scene.demo_scene_nodes.car_parent_id.has_value( ) ) {
        return;
    }

    glm::vec3 velocity = { };

    if ( gui.demo.enable_translation ) {
        velocity = glm::vec3(
            0.1 * sin( volumetric.uniform_buffer.get_data( ).cloud_offset_x * 1000.0 ),
            0,
            0.025
        );
    }

    [[maybe_unused]]
    glm::mat4 transform = glm::translate( glm::identity<glm::mat4>( ), velocity );

    if ( gui.demo.enable_translation ) {
        // nothing here for now, this is scrapped
    }

    const size_t car_id = scene.demo_scene_nodes.car_parent_id.value( );
    if ( !car_root_base_transform.has_value( ) ) {
        car_root_base_transform = scene.nodes[car_id]->transform;
    }

    const glm::mat4& base = car_root_base_transform.value( );
    const glm::vec3 pivot = glm::vec3( base[3] );
    const glm::mat4 yaw_rotation = glm::translate( glm::identity<glm::mat4>( ), pivot ) *
        glm::rotate( glm::identity<glm::mat4>( ),
                     engine::State::GetConst( ).gamestate.yaw,
                     glm::vec3( 0.0f, 1.0f, 0.0f ) ) *
        glm::translate( glm::identity<glm::mat4>( ), -pivot );

    scene::set_transform( scene, car_id, yaw_rotation * base * compute_terrain_tilt( scene ) );
}

void update_wheel_transforms( scene::Scene& scene )
{
    const engine::State& engine = engine::State::GetConst( );

    const float distance = engine.gamestate.integrated_distance_traveled;
    const float radius = 0.5f * wheel_radii.at( std::string( GLTF_FILE_PATH ) );

    const glm::mat4 model = glm::rotate(
        glm::identity<glm::mat4>( ),
        distance / radius,
        glm::vec3( 1.0f, 0.0f, 0.0f )
    );

    const glm::mat4 turn = glm::rotate(
        glm::identity<glm::mat4>( ),
        engine.gamestate.wheel_angle,
        glm::vec3( 0.0f, 1.0f, 0.0f )
    );

    if ( scene.demo_scene_nodes.wheel_back_left_id.has_value( ) ) {
        scene::set_transform( scene, scene.demo_scene_nodes.wheel_back_left_id.value( ), model );
    }
    if ( scene.demo_scene_nodes.wheel_back_right_id.has_value( ) ) {
        scene::set_transform( scene, scene.demo_scene_nodes.wheel_back_right_id.value( ), model );
    }
    if ( scene.demo_scene_nodes.wheel_front_left_id.has_value( ) ) {
        scene::set_transform(
            scene,
            scene.demo_scene_nodes.wheel_front_left_id.value( ),
            turn * model
        );
    }
    if ( scene.demo_scene_nodes.wheel_front_right_id.has_value( ) ) {
        scene::set_transform(
            scene,
            scene.demo_scene_nodes.wheel_front_right_id.value( ),
            turn * model
        );
    }
}

}
