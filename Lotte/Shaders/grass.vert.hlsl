// Grass blade vertex stage: instanced over the scatter buffer, collapsed for hidden chunks and for
// the other LOD's distance half, and bent by the wind field (`Gfx::GrassDraw`).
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
// `GpuCullPass::visibleBuffer()`: the chunk id when the chunk is visible, 0xFFFFFFFF when not.
[[vk::binding(1, 3)]] StructuredBuffer<uint> chunkVisibility : register(t1);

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
    const GrassInstance instance = grassInstances[instanceId];
    const float3 root = instance.position.xyz;

    // The chunk id: the same formula and clamp as `Gfx::grassChunkIndex`.
    const uint chunkCount = max(grass.counts.x, 1u);
    const float chunkSize = max(grass.field.w, 1e-4);
    const int chunkX = clamp(int(floor((root.x - grass.field.x) / chunkSize)), 0,
        int(chunkCount) - 1);
    const int chunkZ = clamp(int(floor((root.z - grass.field.y) / chunkSize)), 0,
        int(chunkCount) - 1);
    const uint chunk = uint(chunkZ) * chunkCount + uint(chunkX);
    const bool hidden = chunkVisibility[chunk] == 0xFFFFFFFFu;

    // The LOD half: the near-mesh draw keeps near blades, the far-mesh draw keeps far ones.
    const float distanceToCamera = length(root - cameraPosition.xyz);
    const bool far = grass.lod.x > 0.0 && distanceToCamera > grass.lod.x;
    const bool collapse = hidden || ((grass.lod.y > 0.5) ? !far : far);

    // Yaw around the root from the instance hash; the blade is scaled by its world height.
    const float yaw = instance.position.w * 6.28318530718;
    const float cosine = cos(yaw);
    const float sine = sin(yaw);
    const float3 local = float3(
        input.position.x * cosine - input.position.z * sine,
        input.position.y,
        input.position.x * sine + input.position.z * cosine) * instance.scale;
    float3 world = root + local;

    // Wind: `Gfx::grassWindOffset` on the CPU; the field UV is shared by the whole blade and the
    // bend weight is the height fraction squared, so the root stays pinned.
    const float frequency = grass.wind.z;
    const float phase = grass.wind.x * frequency;
    const float bend = input.uv.y * input.uv.y;
    const float windX = procLatticeGradient2D(instance.uv.x * frequency + phase,
        instance.uv.y * frequency + phase * 0.5, grass.counts.z + 17u);
    const float windZ = procLatticeGradient2D(instance.uv.x * frequency + phase * 0.5 + 11.0,
        instance.uv.y * frequency - phase, grass.counts.z + 23u);
    world.xz += float2(windX * 2.0 - 1.0, windZ * 2.0 - 1.0) * (grass.wind.y * bend);

    output.normal = float3(
        input.normal.x * cosine - input.normal.z * sine,
        input.normal.y,
        input.normal.x * sine + input.normal.z * cosine);
    output.worldPosition = world;
    output.uv = input.uv;
    output.instanceHash = instance.position.w;
    if (collapse) {
        // Outside the clip volume: the primitive is clipped before it reaches the rasteriser.
        output.position = float4(2.0, 2.0, 2.0, 1.0);
        return output;
    }
    output.position = mul(viewProjection, float4(world, 1.0));
    return output;
}
