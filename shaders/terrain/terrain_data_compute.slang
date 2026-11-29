#include "../common.slang"
#include "../utils.slang"
#include "../clouds/cloud_utils.slang"
#include "terrain_common.slang"

layout( binding = 2, set = 0 ) ConstantBuffer<TerrainData> terrain_data;

layout( binding = 0, set = 1 ) SamplerState linear_sampler;

layout( binding = 0, set = 2 ) ConstantBuffer<GameStateBuffer> gamestate_data;

// height, normal.xz, road distance
layout( binding = 0, set = 3 ) RWTexture2D<float4> terrain_computed_data;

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
