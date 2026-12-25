// Forward hard-skinned vertex stage body, shared by the four palette permutations.
//
// The wrapper module defines the payload form and the device binding before including this
// file; `skin_common.hlsl` reads those defines, gathers the palette and blends the influences:
//
//   lambert_skinned.vert.hlsl          matrix, storage buffer   (the default form)
//   lambert_skinned_tex.vert.hlsl      matrix, RGBA32F texture  (the no-SSBO fallback)
//   lambert_skinned_dq.vert.hlsl       dual quaternion, storage buffer
//   lambert_skinned_dq_tex.vert.hlsl   dual quaternion, RGBA32F texture
//
// After the skin the object transform, the floating-origin offset and the projection follow in
// the same order `lambert.vert.hlsl` uses for its unskinned vertex.
#ifndef LOTTE_LAMBERT_SKINNED_BODY_HLSL
#define LOTTE_LAMBERT_SKINNED_BODY_HLSL
#include "frame_constants.hlsl"
#include "skin_common.hlsl"

[[vk::binding(4, 2)]] cbuffer ObjectConstants : register(b4) {
    column_major float4x4 objectModel;
    float4 objectTint;
};

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float4 colour : COLOR0;
    [[vk::location(3)]] uint4 joints : BLENDINDICES0;
    [[vk::location(4)]] float4 weights : BLENDWEIGHT0;
};

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 normal : NORMAL;
    [[vk::location(1)]] float4 colour : COLOR0;
    [[vk::location(2)]] float3 worldPosition : TEXCOORD2;
    // Object-space (post-skin, pre-model) position for the hashed-alpha object-space stipple.
    [[vk::location(6)]] float3 objectPosition : TEXCOORD6;
};

VsOutput main(VsInput input) {
    VsOutput output;
    const float4x4 skin = skinMatrix(input.joints, input.weights);
    const float4x4 combined = mul(objectModel, skin);
    const float4 local = mul(skin, float4(input.position, 1.0));
    const float4 world = mul(objectModel, local) + float4(worldOrigin.xyz, 0.0);
    output.position = mul(viewProjection, world);
    output.objectPosition = local.xyz;
    output.normal = normalize(mul((float3x3)combined, input.normal));
    output.colour = input.colour * objectTint;
    output.worldPosition = world.xyz;
    return output;
}

#endif // LOTTE_LAMBERT_SKINNED_BODY_HLSL
