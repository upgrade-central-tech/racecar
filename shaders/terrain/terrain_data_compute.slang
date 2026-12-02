#include "../common.slang"
#include "../utils.slang"
#include "../clouds/cloud_utils.slang"
#include "terrain_common.slang"

layout( binding = 2, set = 0 ) ConstantBuffer<TerrainData> terrain_data;

layout( binding = 0, set = 1 ) ConstantBuffer<GameStateBuffer> gamestate_data;

// height, normal.xz, road distance
layout( binding = 0, set = 2 ) RWTexture2D<float4> terrain_computed_data;

float closest_t_on_segment( float2 a, float2 b )
{
    float2 ab = b - a;
    return saturate( -dot( a, ab ) / max( dot( ab, ab ), 1e-8f ) );
}

// https://iquilezles.org/articles/distfunctions2d/
float closest_t_on_quadratic_bezier( float2 A, float2 B, float2 C )
{
    float2 a = B - A;
    float2 b = A - 2.0f * B + C;
    float2 c = 2.0f * a;
    float2 d = A;

    float bb = dot( b, b );
    if ( bb < 1e-6f * max( dot( a, a ), 1e-8f ) ) {
        return closest_t_on_segment( A, C );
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
        return saturate( uv.x + uv.y - kx );
    }

    float z = sqrt( -p );
    float v = acos( clamp( q / ( p * z * 2.0f ), -1.0f, 1.0f ) ) / 3.0f;
    float m = cos( v );
    float n = sin( v ) * 1.732050808f;
    float2 t = saturate( float2( m + m, -n - m ) * z - kx );
    float2 q0 = d + ( c + b * t.x ) * t.x;
    float2 q1 = d + ( c + b * t.y ) * t.y;
    return dot( q0, q0 ) < dot( q1, q1 ) ? t.x : t.y;
}

struct RoadSample {
    float dist;
    float height;
};

RoadSample sample_road( float3 position, float3[ROAD_NUM_POINTS] spline_positions, float3 world_offset )
{
    float2 p = position.xz + world_offset.xz;

    float min_dist_sq = 1e30f;
    float height = 0.0f;
    for ( int i = 0; i < ROAD_NUM_POINTS - 2; i++ ) {
        float2 p0 = spline_positions[i].xz - p;
        float2 p1 = spline_positions[i + 1].xz - p;
        float2 p2 = spline_positions[i + 2].xz - p;

        float2 A = 0.5f * ( p0 + p1 );
        float2 B = p1;
        float2 C = 0.5f * ( p1 + p2 );

        float t = closest_t_on_quadratic_bezier( A, B, C );
        float2 q = A + ( 2.0f * ( B - A ) + ( A - 2.0f * B + C ) * t ) * t;

        if ( dot( q, q ) < min_dist_sq ) {
            float y1 = spline_positions[i + 1].y;
            float yA = 0.5f * ( spline_positions[i].y + y1 );
            float yC = 0.5f * ( y1 + spline_positions[i + 2].y );

            min_dist_sq = dot( q, q );
            height = yA + ( 2.0f * ( y1 - yA ) + ( yA - 2.0f * y1 + yC ) * t ) * t;
        }
    }

    RoadSample road;
    road.dist = sqrt( min_dist_sq );
    road.height = height;
    return road;
}

float terrain_noise_height( float3 base_position, float2 scroll )
{
    float2 world_uv_unwrapped = terrain_world_uv_unwrapped( base_position, scroll );

    float ridge = perlin_noise3D(
                      float3( world_uv_unwrapped.x * 0.05f, 0.0f, world_uv_unwrapped.y * 0.05f ) )
            * 2.0f
        + 1.0f;

    return TERRAIN_HEIGHT_AMPLITUDE * ridge;
}

float terrain_height( float3 base_position, float2 scroll, RoadSample road, float road_width, float blend_width )
{
    float layer = terrain_road_layer( road.dist, road_width, blend_width );
    return lerp( road.height, terrain_noise_height( base_position, scroll ), layer );
}

static const int TERRAIN_DATA_TILE_SIZE = 8;
static const int TERRAIN_DATA_OVERCAST_SIZE = TERRAIN_DATA_TILE_SIZE + 2;
static const int TERRAIN_DATA_OVERCAST_COUNT = TERRAIN_DATA_OVERCAST_SIZE * TERRAIN_DATA_OVERCAST_SIZE;

groupshared float shared_height[TERRAIN_DATA_OVERCAST_COUNT];
groupshared float shared_road_dist[TERRAIN_DATA_OVERCAST_COUNT];

[shader( "compute" )]
[numthreads( TERRAIN_DATA_TILE_SIZE, TERRAIN_DATA_TILE_SIZE, 1 )]
void cs_terrain_data_compute( uint3 thread_id: SV_DispatchThreadID, uint3 group_id: SV_GroupID,
    uint3 group_thread_id: SV_GroupThreadID, uint group_index: SV_GroupIndex )
{
    uint width, height;
    terrain_computed_data.GetDimensions( width, height );

    float2 texel_size = ( 2.0f * TERRAIN_HALF_WIDTH ) / float2( width, height );

    float2 scroll = terrain_data.terrain_data1.xy;
    float3 car_position = gamestate_data.world_position.xyz;
    float road_width = terrain_data.packed_floats1.x;
    float blend_width = terrain_data.packed_floats1.y;

    int2 overcast_origin = int2( group_id.xy ) * TERRAIN_DATA_TILE_SIZE - 1;

    for ( uint i = group_index; i < TERRAIN_DATA_OVERCAST_COUNT; i += TERRAIN_DATA_TILE_SIZE * TERRAIN_DATA_TILE_SIZE )
    {
        int2 texel = overcast_origin + int2( i % TERRAIN_DATA_OVERCAST_SIZE, i / TERRAIN_DATA_OVERCAST_SIZE );
        float2 world_xz = ( float2( texel ) + 0.5f ) * texel_size - TERRAIN_HALF_WIDTH;
        float3 base_position = float3( world_xz.x, 0.0f, world_xz.y );

        RoadSample road
            = sample_road( base_position, gamestate_data.spline_positions, car_position );

        shared_road_dist[i] = road.dist;
        shared_height[i] = terrain_height( base_position, scroll, road, road_width, blend_width );
    }

    // syncthreads
    GroupMemoryBarrierWithGroupSync();

    if ( thread_id.x >= width || thread_id.y >= height ) {
        return;
    }

    int2 local = int2( group_thread_id.xy ) + 1;
    int idx = local.y * TERRAIN_DATA_OVERCAST_SIZE + local.x;

    float height_x0 = shared_height[idx - 1];
    float height_x1 = shared_height[idx + 1];
    float height_z0 = shared_height[idx - TERRAIN_DATA_OVERCAST_SIZE];
    float height_z1 = shared_height[idx + TERRAIN_DATA_OVERCAST_SIZE];

    float3 tangent_x = float3( 2.0f * texel_size.x, height_x1 - height_x0, 0.0f );
    float3 tangent_z = float3( 0.0f, height_z1 - height_z0, 2.0f * texel_size.y );
    float3 normal = normalize( cross( tangent_z, tangent_x ) );

    terrain_computed_data[thread_id.xy]
        = float4( shared_height[idx], normal.x, normal.z, shared_road_dist[idx] );
}
