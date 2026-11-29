#include "../common.slang"
#include "../utils.slang"
#include "../clouds/cloud_utils.slang"
#include "terrain_common.slang"

layout( binding = 2, set = 0 ) ConstantBuffer<TerrainData> terrain_data;

layout( binding = 0, set = 1 ) SamplerState linear_sampler;

layout( binding = 0, set = 2 ) ConstantBuffer<GameStateBuffer> gamestate_data;

// height, normal.xz, road distance
layout( binding = 0, set = 3 ) RWTexture2D<float4> terrain_computed_data;

float dist_sq_to_segment( float2 a, float2 b )
{
    float2 ab = b - a;
    float t = saturate( -dot( a, ab ) / max( dot( ab, ab ), 1e-8f ) );
    float2 closest = a + t * ab;
    return dot( closest, closest );
}

// https://iquilezles.org/articles/distfunctions2d/
float dist_sq_to_quadratic_bezier( float2 A, float2 B, float2 C )
{
    float2 a = B - A;
    float2 b = A - 2.0f * B + C;
    float2 c = 2.0f * a;
    float2 d = A;

    float bb = dot( b, b );
    if ( bb < 1e-6f * max( dot( a, a ), 1e-8f ) ) {
        return dist_sq_to_segment( A, C );
    }

    float kk = 1.0f / bb;
    float kx = kk * dot( a, b );
    float ky = kk * ( 2.0f * dot( a, a ) + dot( d, b ) ) / 3.0f;
    float kz = kk * dot( d, a );

    float p = ky - kx * kx;
    float q = kx * ( 2.0f * kx * kx - 3.0f * ky ) + kz;
    float h = q * q + 4.0f * p * p * p;

    if ( h >= 0.0f ) {
        h = sqrt( h );
        float2 x = ( float2( h, -h ) - q ) / 2.0f;
        float2 uv = sign( x ) * pow( abs( x ), float2( 1.0f / 3.0f ) );
        float t = saturate( uv.x + uv.y - kx );
        float2 q0 = d + ( c + b * t ) * t;
        return dot( q0, q0 );
    }

    float z = sqrt( -p );
    float v = acos( clamp( q / ( p * z * 2.0f ), -1.0f, 1.0f ) ) / 3.0f;
    float m = cos( v );
    float n = sin( v ) * 1.732050808f;
    float2 t = saturate( float2( m + m, -n - m ) * z - kx );
    float2 q0 = d + ( c + b * t.x ) * t.x;
    float2 q1 = d + ( c + b * t.y ) * t.y;
    return min( dot( q0, q0 ), dot( q1, q1 ) );
}

float dist_to_spline( float3 position, float3[ROAD_NUM_POINTS] spline_positions, float3 world_offset ) {
    float2 p = position.xz + world_offset.xz;

    float min_dist_sq = 1e30f;
    for ( int i = 0; i < ROAD_NUM_POINTS - 2; i++ ) {
        float2 p0 = spline_positions[i].xz - p;
        float2 p1 = spline_positions[i + 1].xz - p;
        float2 p2 = spline_positions[i + 2].xz - p;

        min_dist_sq = min(
            min_dist_sq, dist_sq_to_quadratic_bezier( 0.5f * ( p0 + p1 ), p1, 0.5f * ( p1 + p2 ) )
        );
    }
    return sqrt( min_dist_sq );
}

float terrain_height( float3 base_position, float2 scroll, float3[ROAD_NUM_POINTS] spline_positions,
    SamplerState linear_sampler, float3 world_position, float road_width, float blend_width )
{
    float2 layer_uv = terrain_layer_uv( base_position, scroll );
    float2 world_uv_unwrapped = terrain_world_uv_unwrapped( base_position, scroll );

    float dist = dist_to_spline( base_position, spline_positions, world_position );
    float layer = terrain_road_layer( dist, road_width, blend_width );

    float ridge = perlin_noise3D(
                      float3( world_uv_unwrapped.x * 0.5f, 0.0f, world_uv_unwrapped.y * 0.5f ) )
            * 2.0f
        + 1.0f;

    return TERRAIN_HEIGHT_AMPLITUDE * layer * ridge;
}

float3 terrain_height_normal( float3 base_position, float3 world_position, float2 scroll, float3[ROAD_NUM_POINTS] spline_positions,
    SamplerState linear_sampler, float epsilon, float road_width, float blend_width )
{
    float3 dx = float3( epsilon, 0.0f, 0.0f );
    float3 dz = float3( 0.0f, 0.0f, epsilon );

    float height_x0 = terrain_height( base_position - dx, scroll, spline_positions, linear_sampler, world_position, road_width, blend_width );
    float height_x1 = terrain_height( base_position + dx, scroll, spline_positions, linear_sampler, world_position, road_width, blend_width );
    float height_z0 = terrain_height( base_position - dz, scroll, spline_positions, linear_sampler, world_position, road_width, blend_width );
    float height_z1 = terrain_height( base_position + dz, scroll, spline_positions, linear_sampler, world_position, road_width, blend_width );

    float3 tangent_x = float3( 2.0f * epsilon, height_x1 - height_x0, 0.0f );
    float3 tangent_z = float3( 0.0f, height_z1 - height_z0, 2.0f * epsilon );

    return normalize( cross( tangent_z, tangent_x ) );
}

[shader( "compute" )]
[numthreads( 8, 8, 1 )]
void cs_terrain_data_compute( uint3 thread_id: SV_DispatchThreadID )
{
    uint width, height;
    terrain_computed_data.GetDimensions( width, height );

    if ( thread_id.x >= width || thread_id.y >= height ) {
        return;
    }

    float2 uv = ( float2( thread_id.xy ) + 0.5f ) / float2( width, height );
    float2 world_xz = ( uv - 0.5f ) * ( 2.0f * TERRAIN_HALF_WIDTH );
    float3 base_position = float3( world_xz.x, 0.0f, world_xz.y );

    float2 scroll = terrain_data.terrain_data1.xy;
    float3 car_position = gamestate_data.world_position.xyz;
    float road_width = terrain_data.packed_floats1.x;
    float blend_width = terrain_data.packed_floats1.y;
    float normal_epsilon = terrain_data.packed_floats1.z;

    float terrain_y = terrain_height( base_position, scroll, gamestate_data.spline_positions,
        linear_sampler, car_position, road_width, blend_width );
    float3 normal = terrain_height_normal( base_position, car_position, scroll,
        gamestate_data.spline_positions, linear_sampler, normal_epsilon, road_width, blend_width );
    float road_dist = dist_to_spline( base_position, gamestate_data.spline_positions, car_position );

    terrain_computed_data[thread_id.xy] = float4( terrain_y, normal.x, normal.z, road_dist );
}
