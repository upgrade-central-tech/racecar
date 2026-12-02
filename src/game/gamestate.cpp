#include "gamestate.h"

#include "../engine/descriptor_set.hpp"
#include "../engine/state.hpp"
#include "../scene/scene.hpp"
#include "../settings.h"
#include "../terrain/terrain_procedural.h"
#include "autodrive.hpp"
#include "roadgen.hpp"

#include <glm/common.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/ext/scalar_constants.hpp>
#include <glm/geometric.hpp>
#include <vulkan/vulkan_core.h>

#include <optional>

namespace racecar {

static const float MAX_SPEED = 80.0f;
static const float MAX_WHEEL_ANGLE = glm::radians( 40.0f );
static const float WHEEL_TURNING_RATE = glm::radians( 50.0f );
static const float TURNING_DRAG = 0.1f;

void update_game_state( const scene::Scene& scene )
{
    engine::State& state = engine::State::GetMut( );
    GameState& gamestate = state.gamestate;

    const float back_axle_z = scene.demo_scene_nodes.back_axle_local_z;
    const float wheelbase = scene.demo_scene_nodes.front_axle_local_z - back_axle_z;

    const bool autodrive = RuntimeSettings::GetEnabled( RacecarSettings::AUTODRIVE );

    const bool* key_states = SDL_GetKeyboardState( nullptr );

    // this should eventually be moved to the predicate fn of control_lock
    const bool controls_locked = autodrive ||
        RuntimeSettings::GetEnabled( RacecarSettings::CONTROL_LOCK );

    const bool up_pressed = !controls_locked && key_states[SDL_SCANCODE_UP];
    const bool down_pressed = !controls_locked && key_states[SDL_SCANCODE_DOWN];
    const bool left_pressed = !controls_locked && key_states[SDL_SCANCODE_LEFT];
    const bool right_pressed = !controls_locked && key_states[SDL_SCANCODE_RIGHT];

    std::optional<AutodriveCommand> autodrive_command;
    if ( autodrive ) {
        autodrive_command = compute_autodrive( gamestate, back_axle_z, wheelbase );
    }

    if ( autodrive_command.has_value( ) ) {
        gamestate.speed_lock = false;
        gamestate.acceleration = autodrive_command->acceleration;
    } else if ( up_pressed ) {
        gamestate.speed_lock = false;
        gamestate.acceleration = THROTTLE_ACCELERATION;
    } else if ( down_pressed ) {
        gamestate.speed_lock = false;
        gamestate.acceleration = BRAKE_ACCELERATION;
    } else {
        gamestate.acceleration = gamestate.speed_lock ? 0.0f : -10.0f;
    }

    gamestate.speed += float( state.delta ) * gamestate.acceleration;
    gamestate.speed = glm::clamp( gamestate.speed, 0.0f, MAX_SPEED );

    // front wheel turning
    bool wheel_turn_input = left_pressed || right_pressed;

    if ( autodrive_command.has_value( ) ) {
        const float max_step = WHEEL_TURNING_RATE * float( state.delta );
        const float target_angle = glm::clamp(
            autodrive_command->wheel_angle,
            -MAX_WHEEL_ANGLE,
            MAX_WHEEL_ANGLE
        );
        gamestate
            .wheel_angle += glm::clamp( target_angle - gamestate.wheel_angle, -max_step, max_step );
    } else if ( wheel_turn_input ) {
        const float steer_input = ( left_pressed ? 1.0f : 0.0f ) - ( right_pressed ? 1.0f : 0.0f );

        gamestate.wheel_angle = glm::clamp(
            gamestate.wheel_angle + steer_input * WHEEL_TURNING_RATE * float( state.delta ),
            -MAX_WHEEL_ANGLE,
            MAX_WHEEL_ANGLE
        );
    } else {
        if ( glm::abs( gamestate.wheel_angle ) > glm::epsilon<float>( ) ) {
            if ( gamestate.wheel_angle > 0.0f ) {
                gamestate.wheel_angle = glm::clamp(
                    gamestate.wheel_angle - WHEEL_TURNING_RATE * float( state.delta ),
                    0.0f,
                    MAX_WHEEL_ANGLE
                );
            } else {
                gamestate.wheel_angle = glm::clamp(
                    gamestate.wheel_angle + WHEEL_TURNING_RATE * float( state.delta ),
                    -MAX_WHEEL_ANGLE,
                    0.0f
                );
            }
        }
    }

    const float speed_sq = gamestate.speed * gamestate.speed;
    if ( speed_sq > 0.0f ) {
        const float grip_wheel_angle = glm::atan( wheelbase * MAX_LATERAL_ACCELERATION / speed_sq );
        gamestate
            .wheel_angle = glm::clamp( gamestate.wheel_angle, -grip_wheel_angle, grip_wheel_angle );
    }

    const float lateral_acceleration = speed_sq * glm::abs( glm::tan( gamestate.wheel_angle ) ) /
        wheelbase;
    gamestate.speed = glm::max(
        gamestate.speed - TURNING_DRAG * lateral_acceleration * float( state.delta ),
        0.0f
    );

    recenter_road(
        gamestate.spline_positions,
        gamestate.world_position,
        &gamestate.road_integrated_dist
    );

    for ( glm::vec3& point : gamestate.spline_positions ) {
        point.y = geometry::terrain_noise_height( glm::vec2( point.x, point.z ) );
    }

    // car movement with steering
    const float distance = gamestate.speed * static_cast<float>( state.delta );
    gamestate.integrated_distance_traveled += distance;

    glm::vec2 heading = glm::vec2( glm::sin( gamestate.yaw ), glm::cos( gamestate.yaw ) );
    glm::vec2 back_axle_position = gamestate.world_position + back_axle_z * heading +
        heading * distance;

    gamestate.yaw += distance * glm::tan( gamestate.wheel_angle ) / wheelbase;

    heading = glm::vec2( glm::sin( gamestate.yaw ), glm::cos( gamestate.yaw ) );
    gamestate.world_position = back_axle_position - back_axle_z * heading;
}

void initialize_gamestate_buffer(
    UniformBuffer<ub_data::GameStateBuffer>* out_buffer, engine::DescriptorSet* out_desc_set
)
{
    const engine::State& engine = engine::State::GetConst( );

    *out_buffer = create_uniform_buffer<ub_data::GameStateBuffer>( { }, engine.frame_overlap );

    *out_desc_set = engine::generate_descriptor_set(
        {
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, // gamestate
        },
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT |
            VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT | VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT
    );

    engine::update_descriptor_set_uniform( *out_desc_set, *out_buffer, 0 );
}

void update_gamestate_buffer( UniformBuffer<ub_data::GameStateBuffer>& buffer )
{
    const engine::State& engine = engine::State::GetConst( );

    ub_data::GameStateBuffer gamestate_ub = buffer.get_data( );

    gamestate_ub.world_position = glm::vec4(
        engine.gamestate.world_position.x,
        0.0f,
        engine.gamestate.world_position.y,
        1.0f
    );
    for ( size_t i = 0; i < ub_data::ROAD_NUM_POINTS; i++ ) {
        gamestate_ub.spline_positions[i] = glm::vec4( engine.gamestate.spline_positions[i], 0.0f );
    }

    buffer.set_data( gamestate_ub );
    buffer.update( engine.get_frame_index( ) );
}

}
