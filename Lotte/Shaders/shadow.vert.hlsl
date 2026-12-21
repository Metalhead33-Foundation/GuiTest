// The directional shadow map's depth-only vertex stage.
//
// The light camera is a single orthographic `lightViewProjection` block; the fragment stage writes
// the depth attachment and nothing else. `ObjectUniforms` (`b4`) supplies the per-caster model
// transform with an identity default, matching the forward path. The skinned variant is
// `shadow_skinned.vert.hlsl`, which adds the same palette binding at slot 0 of set 3 that
// `lambert_skinned.vert` uses.

[[vk::binding(4, 2)]] cbuffer ObjectConstants : register(b4) {
    column_major float4x4 objectModel;
    float4 objectTint;
};

[[vk::binding(0, 2)]] cbuffer ShadowConstants : register(b0) {
    column_major float4x4 lightViewProjection;
    float4 worldOrigin; // xyz floating-origin translation added back to local positions
};

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
};

struct VsOutput {
    float4 position : SV_Position;
};

VsOutput main(VsInput input) {
    VsOutput output;
    const float3 world = mul(objectModel, float4(input.position, 1.0)).xyz + worldOrigin.xyz;
    output.position = mul(lightViewProjection, float4(world, 1.0));
    return output;
}
