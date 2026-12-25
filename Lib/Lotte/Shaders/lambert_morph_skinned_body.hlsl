// Forward morphing, hard-skinned vertex stage body, shared by the four palette permutations.
//
// The morph deltas are applied in local space before the palette, the same order the base
// skinned path applies the skin, so a morph target and a joint pose compose the way glTF
// defines them (morph first, then skin).
#ifndef LOTTE_LAMBERT_MORPH_SKINNED_BODY_HLSL
#define LOTTE_LAMBERT_MORPH_SKINNED_BODY_HLSL
#include "morph_common.hlsl"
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
    // Object-space (post-morph, post-skin, pre-model) position for the object-space stipple.
    [[vk::location(6)]] float3 objectPosition : TEXCOORD6;
};

VsOutput main(VsInput input, uint vertexId : SV_VertexID) {
    VsOutput output;
    float3 position = input.position;
    float3 normal = input.normal;
    float4 unusedTangent = float4(0.0, 0.0, 0.0, 0.0);
    applyMorph(vertexId, position, normal, unusedTangent);

    const float4x4 skin = skinMatrix(input.joints, input.weights);
    const float4x4 combined = mul(objectModel, skin);
    const float4 local = mul(skin, float4(position, 1.0));
    const float4 world = mul(objectModel, local) + float4(worldOrigin.xyz, 0.0);
    output.position = mul(viewProjection, world);
    output.objectPosition = local.xyz;
    output.normal = normalize(mul((float3x3)combined, normal));
    output.colour = input.colour * objectTint;
    output.worldPosition = world.xyz;
    return output;
}

#endif // LOTTE_LAMBERT_MORPH_SKINNED_BODY_HLSL
