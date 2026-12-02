#pragma once

#include "../engine/ub_data.hpp"

#include <glm/common.hpp>
#include <glm/glm.hpp>

namespace racecar {

static constexpr float ROAD_MAX_TURNING_ANGLE = 30.0f;

struct ClosestPointData {
    float dist_sq;
    float t;
};

ClosestPointData closest_point_on_quadratic_bezier( glm::vec2 A, glm::vec2 B, glm::vec2 C );

void recenter_road(
    std::array<glm::vec3, ub_data::ROAD_NUM_POINTS>& points,
    glm::vec2 position,
    float* road_integrated_dist
);

}
