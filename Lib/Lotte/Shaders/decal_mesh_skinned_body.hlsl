// Skinned mesh-decal vertex stage body, shared by the four palette permutations.
//
// The wrapper module defines the payload form and the device binding before including this file;
// `skin_common.hlsl` reads those defines, exactly as it does for `lambert_skinned_body.hlsl`.
// The clipped vertex carries the skinning of the surface the decal was projected onto
// (`DecalTriangle::skin`, blended per clipped vertex by `decalSkinAt` at clip time), so a decal on
// a skinned mesh follows its pose. A vertex with no influence - a decal clipped from a static
// surface - is left in place instead of collapsing to the palette origin.
#ifndef LOTTE_DECAL_MESH_SKINNED_BODY_HLSL
#define LOTTE_DECAL_MESH_SKINNED_BODY_HLSL
#include "skin_common.hlsl"

[[vk::binding(0, 2)]] cbuffer DecalMeshConstants : register(b0) {
    column_major float4x4 viewProjection;
    float4 parameters; // x opacity, y/z/w reserved
};

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    [[vk::location(2)]] uint4 joints : BLENDINDICES0;
    [[vk::location(3)]] float4 weights : BLENDWEIGHT0;
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

VsOutput main(VsInput input) {
    VsOutput output;
    const float weightSum = dot(input.weights, float4(1.0, 1.0, 1.0, 1.0));
    const float3 skinned = weightSum > 0.0
        ? mul(skinMatrix(input.joints, input.weights), float4(input.position, 1.0)).xyz
        : input.position;
    output.position = mul(viewProjection, float4(skinned, 1.0));
    output.uv = input.uv;
    return output;
}

#endif // LOTTE_DECAL_MESH_SKINNED_BODY_HLSL
