// Per-object rigid dynamic motion-vector vertex stage (`Gfx::VelocityPass::recordDynamic`).
//
// Projects each vertex through both the current and previous frame's canonical view-projection
// and object model matrices so `velocity_dynamic.frag.hlsl` can overwrite the camera-only velocity
// emitted by `velocity.comp.hlsl` on moving geometry.
[[vk::binding(0, 2)]] cbuffer DynamicVelocityConstants : register(b0) {
    column_major float4x4 currentViewProjection;
    column_major float4x4 previousViewProjection;
    column_major float4x4 currentModel;
    column_major float4x4 previousModel;
    float4 currentWorldOrigin;  // xyz origin, w = yUp flag (1 on y-up targets, 0 on y-down)
    float4 previousWorldOrigin; // xyz previous origin, w = reserved
};

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
};

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float4 currentClip : TEXCOORD0;
    [[vk::location(1)]] float4 previousClip : TEXCOORD1;
    [[vk::location(2)]] float yUp : TEXCOORD2;
};

VsOutput main(VsInput input) {
    VsOutput output;
    const float4 currentWorld = float4(
        mul(currentModel, float4(input.position, 1.0)).xyz + currentWorldOrigin.xyz, 1.0);
    const float4 previousWorld = float4(
        mul(previousModel, float4(input.position, 1.0)).xyz + previousWorldOrigin.xyz, 1.0);
    output.currentClip = mul(currentViewProjection, currentWorld);
    output.previousClip = mul(previousViewProjection, previousWorld);
    output.position = output.currentClip;
    output.yUp = currentWorldOrigin.w;
    return output;
}
