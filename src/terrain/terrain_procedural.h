#pragma once

#include "../engine/ub_data.hpp"

#include <glm/glm.hpp>

#include <array>

namespace racecar::geometry {

// TERRAIN_HEIGHT_AMPLITUDE in terrain_common.slang
inline constexpr float TERRAIN_HEIGHT_AMPLITUDE = 2.0f;

float perlin_noise3D( glm::vec3 p );

float terrain_road_dist(
    glm::vec2 world_xz,
    const std::array<glm::vec3, ub_data::ROAD_NUM_POINTS>& spline_positions
);

float terrain_height(
    glm::vec2 world_xz,
    const std::array<glm::vec3, ub_data::ROAD_NUM_POINTS>& spline_positions,
    float road_width,
    float blend_width
);

}
