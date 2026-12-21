#include "terrain_procedural.h"

#include "../game/roadgen.hpp"
#include "terrain.hpp"

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <bit>
#include <cstdint>
#include <limits>

namespace racecar::geometry {

namespace {

uint32_t wang32( uint32_t x )
{
    x = ( x ^ 61u ) ^ ( x >> 16 );
    x *= 9u;
    x ^= x >> 4;
    x *= 0x27d4eb2du;
    x ^= x >> 15;
    return x;
}

float rand_float( float seed )
{
    return float( wang32( std::bit_cast<uint32_t>( seed ) ) & 0x00FFFFFFu ) / 16777216.0f;
}

uint32_t hash_float3( glm::vec3 p )
{
    return std::bit_cast<uint32_t>( p.x ) * 73856093u ^ std::bit_cast<uint32_t>( p.y ) * 19349663u ^
        std::bit_cast<uint32_t>( p.z ) * 83492791u;
}

float rand_float3( glm::vec3 p ) { return rand_float( float( hash_float3( p ) ) ); }

glm::vec3 rand_float3_float3( glm::vec3 p )
{
    float x = rand_float3( glm::vec3( float( hash_float3( p ) ) ) );
    float y = rand_float( x );
    float z = rand_float( y );
    return glm::normalize( 2.0f * glm::vec3( x, y, z ) - glm::vec3( 1.0f ) );
}

}

float perlin_noise3D( glm::vec3 p )
{
    glm::vec3 grid_cell = glm::floor( p );
    glm::vec3 fractional = p - grid_cell;

    glm::vec3 w = fractional * fractional * ( 3.0f - 2.0f * fractional );

    auto corner = [&]( glm::vec3 offset ) {
        return glm::dot( rand_float3_float3( grid_cell + offset ), fractional - offset );
    };

    float f000 = corner( glm::vec3( 0.0f, 0.0f, 0.0f ) );
    float f010 = corner( glm::vec3( 0.0f, 1.0f, 0.0f ) );
    float f100 = corner( glm::vec3( 1.0f, 0.0f, 0.0f ) );
    float f110 = corner( glm::vec3( 1.0f, 1.0f, 0.0f ) );
    float f001 = corner( glm::vec3( 0.0f, 0.0f, 1.0f ) );
    float f011 = corner( glm::vec3( 0.0f, 1.0f, 1.0f ) );
    float f101 = corner( glm::vec3( 1.0f, 0.0f, 1.0f ) );
    float f111 = corner( glm::vec3( 1.0f, 1.0f, 1.0f ) );

    float f00 = glm::mix( f000, f001, w.z );
    float f01 = glm::mix( f010, f011, w.z );
    float f10 = glm::mix( f100, f101, w.z );
    float f11 = glm::mix( f110, f111, w.z );

    float xm1 = glm::mix( f00, f10, w.x );
    float xm2 = glm::mix( f01, f11, w.x );

    return glm::mix( xm1, xm2, w.y );
}

namespace {

struct RoadSample {
    float dist;
    float height;
};

RoadSample sample_road(
    glm::vec2 world_xz, const std::array<glm::vec3, ub_data::ROAD_NUM_POINTS>& spline_positions
)
{
    float min_dist_sq = std::numeric_limits<float>::max( );
    float height = 0.0f;

    for ( size_t i = 0; i + 2 < spline_positions.size( ); i++ ) {
        glm::vec2 p0 = glm::vec2( spline_positions[i].x, spline_positions[i].z ) - world_xz;
        glm::vec2 p1 = glm::vec2( spline_positions[i + 1].x, spline_positions[i + 1].z ) - world_xz;
        glm::vec2 p2 = glm::vec2( spline_positions[i + 2].x, spline_positions[i + 2].z ) - world_xz;

        ClosestPointData closest = closest_point_on_quadratic_bezier(
            0.5f * ( p0 + p1 ),
            p1,
            0.5f * ( p1 + p2 )
        );

        if ( closest.dist_sq < min_dist_sq ) {
            float t = closest.t;
            float y1 = spline_positions[i + 1].y;
            float yA = 0.5f * ( spline_positions[i].y + y1 );
            float yC = 0.5f * ( y1 + spline_positions[i + 2].y );

            min_dist_sq = closest.dist_sq;
            height = yA + ( 2.0f * ( y1 - yA ) + ( yA - 2.0f * y1 + yC ) * t ) * t;
        }
    }

    return { glm::sqrt( min_dist_sq ), height };
}

float terrain_road_layer( float road_dist, float road_width, float blend_width )
{
    return glm::clamp(
        glm::smoothstep( road_width, road_width + blend_width, road_dist ),
        0.0f,
        1.0f
    );
}

}

float terrain_noise_height( glm::vec2 world_xz )
{
    glm::vec2 world_uv_unwrapped = world_xz * TERRAIN_WORLD_SCALE;

    float ridge = perlin_noise3D(
                      glm::vec3( world_uv_unwrapped.x * 0.05f, 0.0f, world_uv_unwrapped.y * 0.05f )
                  ) *
            2.0f +
        1.0f;

    return TERRAIN_HEIGHT_AMPLITUDE * ridge;
}

float terrain_height(
    glm::vec2 world_xz,
    const std::array<glm::vec3, ub_data::ROAD_NUM_POINTS>& spline_positions,
    float road_width,
    float blend_width
)
{
    RoadSample road = sample_road( world_xz, spline_positions );
    float layer = terrain_road_layer( road.dist, road_width, blend_width );
    return glm::mix( road.height, terrain_noise_height( world_xz ), layer );
}

}
