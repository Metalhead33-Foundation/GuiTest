// Grass shadow vertex stage: the same blade placement as `grass.vert` (`grassBladeWorld` in
// `grass_common.hlsl`: yaw, height scale, wind) projected through the cascade's light camera.
//
// The shadow vote keeps every instance of a visible chunk in one compact list (the shadow casts a
// single mesh, no LOD split), so `instanceId` indexes `nearInstances` and the draw is one
// `DrawIndexedIndirectCommand` whose `instanceCount` the compact shader fills.
#include "grass_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<GrassInstance> grassInstances : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<uint> nearInstances : register(t1);

// `Gfx::GrassDraw`'s shadow block: the light camera's combined view-projection (64 bytes).
[[vk::binding(3, 2)]] cbuffer GrassShadowBlock : register(b3) {
    column_major float4x4 cascadeLightViewProjection; // the cascade's, not FrameConstants' primary
};

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float2 uv : TEXCOORD0;
};

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] nointerpolation float instanceHash : TEXCOORD1;
};

VsOutput main(VsInput input, uint instanceId : SV_InstanceID) {
    VsOutput output;
    const uint instanceIndex = nearInstances[instanceId];
    if (instanceIndex >= grass.counts.y) {
        output.position = float4(2.0, 2.0, 2.0, 1.0);
        output.uv = float2(0.0, 0.0);
        output.instanceHash = 0.0;
        return output;
    }
    const GrassInstance instance = grassInstances[instanceIndex];
    const float3 world = grassBladeWorld(instance, input.position, input.uv.y, grass.wind.x,
        grass.wind.y, grass.wind.z, grass.counts.z);
    output.position = mul(cascadeLightViewProjection, float4(world, 1.0));
    output.uv = input.uv;
    output.instanceHash = instance.position.w;
    return output;
}
