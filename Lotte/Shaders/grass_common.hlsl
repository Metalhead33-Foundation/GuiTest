// Shared grass stage code: the scatter record, the draw constants and the frame block.
//
// Included by `grass.vert.hlsl` and `grass.frag.hlsl`. The record matches `Gfx::GrassInstance` and
// `Gfx::GrassDraw::Constants` (`Lotte/GFX/LteGrass.hpp`) member for member; the formulas that read
// them are the twins of the CPU references (`grassChunkIndex`, `grassWindOffset`,
// `grassLodForDistance` there, `shadeDirectionalPbr` in `pbr_shading.hlsl`).
#ifndef LOTTE_GRASS_COMMON_HLSL
#define LOTTE_GRASS_COMMON_HLSL

#include "frame_constants.hlsl"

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

#endif // LOTTE_GRASS_COMMON_HLSL
