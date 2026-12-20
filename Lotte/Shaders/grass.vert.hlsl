// Grass blade vertex stage: one instanced draw per LOD over the compacted instance lists
// (`grass_cull.comp` + `grass_compact.comp` write them), bent by the wind field (`Gfx::GrassDraw`).
// The draw is one `DrawIndexedIndirectCommand`: `instanceId` indexes the compact list, the list
// entry indexes the scatter buffer - so culled and wrong-LOD blades never reach this stage and no
// base-instance draw is needed (Vulkan 1.0 has none).
//
// The blade meshes are unit-tall strips rooted at y = 0 (`grassBladeMesh`/`grassQuadMesh`), so the
// instance scale is the world height and `uv.y` is the height fraction. The reference for the
// wind bend and the pivot rotation is Acerola's `ModelGrass.shader`
// (<https://github.com/GarrettGunnell/Grass>, MIT); the noise is `procLatticeGradient2D`
// (`procedural_noise.hlsl`), the twin of `EuphNoise`'s `latticeGradient2D`, so `grassWindOffset`
// on the CPU is the same curve.
#include "procedural_noise.hlsl"
#include "grass_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<GrassInstance> grassInstances : register(t0);
// The compact lists `grass_compact.comp` fills; the far draw (`grass.lod.y > 0.5`) reads slot 2.
[[vk::binding(1, 3)]] StructuredBuffer<uint> nearInstances : register(t1);
[[vk::binding(2, 3)]] StructuredBuffer<uint> farInstances : register(t2);

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float2 uv : TEXCOORD0;
};

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 normal : NORMAL;
    [[vk::location(1)]] float3 worldPosition : TEXCOORD0;
    [[vk::location(2)]] float2 uv : TEXCOORD1;
    [[vk::location(3)]] nointerpolation float instanceHash : TEXCOORD2;
};

VsOutput main(VsInput input, uint instanceId : SV_InstanceID) {
    VsOutput output;
    const bool farPass = grass.lod.y > 0.5;
    const uint instanceIndex = farPass ? farInstances[instanceId] : nearInstances[instanceId];
    if (instanceIndex >= grass.counts.y) {
        // A stale list entry cannot be drawn; collapse it outside the clip volume.
        output.position = float4(2.0, 2.0, 2.0, 1.0);
        output.normal = float3(0.0, 1.0, 0.0);
        output.worldPosition = float3(0.0, 0.0, 0.0);
        output.uv = float2(0.0, 0.0);
        output.instanceHash = 0.0;
        return output;
    }
    const GrassInstance instance = grassInstances[instanceIndex];

    // Yaw, height scale and the wind bend: `grassBladeWorld` in `grass_common.hlsl`, the twin of
    // `Gfx::grassWindOffset`, shared with the shadow vertex stage.
    const float3 world = grassBladeWorld(instance, input.position, input.uv.y, grass.wind.x,
        grass.wind.y, grass.wind.z, grass.counts.z);
    output.normal = grassRotateYaw(input.normal, instance.position.w);
    output.worldPosition = world;
    output.uv = input.uv;
    output.instanceHash = instance.position.w;
    output.position = mul(viewProjection, float4(world, 1.0));
    return output;
}
