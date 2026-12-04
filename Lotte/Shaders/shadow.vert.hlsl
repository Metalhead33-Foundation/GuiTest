// The directional shadow map's depth-only vertex stage.
//
// The light camera is a single orthographic `lightViewProjection` block; the fragment stage writes
// the depth attachment and nothing else. A skinned shadow caster needs the same palette binding as
// the forward skinned stage, so `lambert_skinned.vert` remains the module to extend when the shadow
// pass grows that option; this first pass deliberately covers the static caster.

[[vk::binding(0, 0)]] cbuffer ShadowConstants : register(b0) {
    column_major float4x4 lightViewProjection;
};

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
};

struct VsOutput {
    float4 position : SV_Position;
};

VsOutput main(VsInput input) {
    VsOutput output;
    output.position = mul(lightViewProjection, float4(input.position, 1.0));
    return output;
}
