// Morphing, hard-skinned directional shadow caster body, shared by the four palette
// permutations. Morph deltas are applied before the palette, as in the forward stage.
#ifndef LOTTE_SHADOW_MORPH_SKINNED_BODY_HLSL
#define LOTTE_SHADOW_MORPH_SKINNED_BODY_HLSL
#include "morph_common.hlsl"
#include "skin_common.hlsl"

[[vk::binding(4, 2)]] cbuffer ObjectConstants : register(b4) {
    column_major float4x4 objectModel;
    float4 objectTint;
};

[[vk::binding(0, 2)]] cbuffer ShadowConstants : register(b0) {
    column_major float4x4 lightViewProjection;
    float4 worldOrigin;
};

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] uint4 joints : BLENDINDICES0;
    [[vk::location(2)]] float4 weights : BLENDWEIGHT0;
};

struct VsOutput {
    float4 position : SV_Position;
};

VsOutput main(VsInput input, uint vertexId : SV_VertexID) {
    VsOutput output;
    float3 position = input.position;
    float3 unusedNormal = float3(0.0, 0.0, 0.0);
    float4 unusedTangent = float4(0.0, 0.0, 0.0, 0.0);
    applyMorph(vertexId, position, unusedNormal, unusedTangent);

    const float4x4 skin = skinMatrix(input.joints, input.weights);
    const float4x4 combined = mul(objectModel, skin);
    const float4 world = mul(combined, float4(position, 1.0))
                       + float4(worldOrigin.xyz, 0.0);
    output.position = mul(lightViewProjection, world);
    return output;
}

#endif // LOTTE_SHADOW_MORPH_SKINNED_BODY_HLSL
