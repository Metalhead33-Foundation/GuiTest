// Shared grass stage code: the scatter record, the draw constants and the frame block.
//
// Included by `grass.vert.hlsl` and `grass.frag.hlsl`. The record matches `Gfx::GrassInstance` and
// `Gfx::GrassDraw::Constants` (`Lotte/GFX/LteGrass.hpp`) member for member; the formulas that read
// them are the twins of the CPU references (`grassChunkIndex`, `grassWindOffset`,
// `grassLodForDistance` there, `shadeDirectionalPbr` in `pbr_shading.hlsl`).
#ifndef LOTTE_GRASS_COMMON_HLSL
#define LOTTE_GRASS_COMMON_HLSL

#include "frame_constants.hlsl"
#include "procedural_noise.hlsl"

struct GrassInstance {
    float4 position;    // xyz world root, w per-instance hash
    float2 uv;          // world UV across the field
    float displacement; // height sample at the root
    float scale;        // blade height in world units
};

// `Gfx::GrassDraw::Constants`, member for member (80 bytes).
struct GrassConstants {
    float4 wind;   // x time, y windStrength, z windFrequency, w unused
    float4 field;  // x fieldMinX, y fieldMinZ, z extent, w chunkSize
    float4 lod;    // x lodDistance, y farLodPass (0 = near mesh draw, 1 = far mesh draw)
    uint4 counts;  // x chunkCount, y instanceCount, z seed, w unused
    float4 colour; // rgb blade tint multiplier, a unused
};
[[vk::binding(1, 2)]] cbuffer GrassBlock : register(b1) { GrassConstants grass; };

// `Gfx::GrassDraw::CullSettings`, member for member (80 bytes): the compaction vote's input.
struct GrassCullSettings {
    float4 field;  // x fieldMinX, y fieldMinZ, z extent, w chunkSize
    float4 lod;    // x lodDistance, y nearEnabled, z farEnabled, w reserved
    float4 camera; // xyz eye position, w reserved
    uint4 counts;  // x chunkCount, y instanceCount, z seed, w reserved
    uint4 limits;  // x maxInstances, yzw reserved
};

// Procedural blade silhouette, twin of `Gfx::grassStrandCoverage`: a tapered strip, 1 on the
// centre line and 0 at the edges; the tip narrows to a point.
float grassStrandCoverage(float2 uv) {
    const float height = saturate(uv.y);
    const float halfWidth = lerp(0.5, 0.08, height);
    const float edge = abs(uv.x - 0.5);
    return 1.0 - smoothstep(halfWidth * 0.75, halfWidth, edge);
}

// The blade's world position for a local vertex: yaw from the instance hash, height scale and the
// wind bend (the twin of `Gfx::grassWindOffset`: the field UV is shared by the blade, the bend
// weight is the height fraction squared so the root stays pinned, seeds are `seed + 17` and
// `seed + 23`). Shared by `grass.vert` and `grass_shadow.vert`, and the yaw rotation of a normal.
float3 grassRotateYaw(float3 value, float hash) {
    const float yaw = hash * 6.28318530718;
    const float cosine = cos(yaw);
    const float sine = sin(yaw);
    return float3(value.x * cosine - value.z * sine, value.y, value.x * sine + value.z * cosine);
}

float3 grassBladeWorld(GrassInstance instance, float3 localPosition, float heightFraction,
                       float time, float windStrength, float windFrequency, uint seed) {
    const float3 local = grassRotateYaw(localPosition, instance.position.w) * instance.scale;
    float3 world = instance.position.xyz + local;
    const float phase = time * windFrequency;
    const float bend = heightFraction * heightFraction;
    const float windX = procLatticeGradient2D(instance.uv.x * windFrequency + phase,
        instance.uv.y * windFrequency + phase * 0.5, seed + 17u);
    const float windZ = procLatticeGradient2D(instance.uv.x * windFrequency + phase * 0.5 + 11.0,
        instance.uv.y * windFrequency - phase, seed + 23u);
    world.xz += float2(windX * 2.0 - 1.0, windZ * 2.0 - 1.0) * (windStrength * bend);
    return world;
}

#endif // LOTTE_GRASS_COMMON_HLSL
