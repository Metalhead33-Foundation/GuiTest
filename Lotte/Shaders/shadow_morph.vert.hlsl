// Morphing direction shadow caster (`Gfx::ShadowPass::createMorphed`).
//
// Position deltas are applied in local space before the object transform and floating-origin
// offset, matching the forward morph path so a morphed receiver and its caster agree.
#include "morph_common.hlsl"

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
};

struct VsOutput {
    float4 position : SV_Position;
};

VsOutput main(VsInput input, uint vertexId : SV_VertexID) {
    VsOutput output;
    float3 position = input.position;
    float3 normal = float3(0.0, 0.0, 0.0);
    float4 tangent = float4(0.0, 0.0, 0.0, 0.0);
    applyMorph(vertexId, position, normal, tangent);
    const float3 world = mul(objectModel, float4(position, 1.0)).xyz + worldOrigin.xyz;
    output.position = mul(lightViewProjection, float4(world, 1.0));
    return output;
}
