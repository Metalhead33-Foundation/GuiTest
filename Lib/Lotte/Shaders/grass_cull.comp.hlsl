// Grass instance vote: one thread per scattered blade decides whether its chunk survived the
// `GpuCullPass` vote and which LOD half it belongs to. This is the vote half of the CPU reference
// `Gfx::compactGrassInstances`; `grass_compact.comp` turns the votes into the compact lists.
//
// Vote values: 0 = culled (hidden chunk, or the LOD mesh is not drawn), 1 = near list, 2 = far.
// The chunk id formula matches `Gfx::grassChunkIndex` and `GpuCullPass`'s visibility buffer.
#include "grass_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<GrassInstance> grassInstances : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<uint> chunkVisibility : register(t1);
[[vk::binding(2, 3)]] StructuredBuffer<GrassCullSettings> settings : register(t2);
[[vk::binding(3, 3)]] RWStructuredBuffer<uint> votes : register(u3);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint instance = id.x;
    const GrassCullSettings cull = settings[0];
    if (instance >= cull.counts.y) {
        return;
    }
    const GrassInstance blade = grassInstances[instance];
    const float3 root = blade.position.xyz;
    const uint chunkCount = max(cull.counts.x, 1u);
    const float chunkSize = max(cull.field.w, 1e-4);
    const int chunkX = clamp(int(floor((root.x - cull.field.x) / chunkSize)), 0,
        int(chunkCount) - 1);
    const int chunkZ = clamp(int(floor((root.z - cull.field.y) / chunkSize)), 0,
        int(chunkCount) - 1);
    const uint chunk = uint(chunkZ) * chunkCount + uint(chunkX);
    const bool visible = chunkVisibility[chunk] != 0xFFFFFFFFu;
    const float distanceToCamera = length(root - cull.camera.xyz);
    const bool far = cull.lod.x > 0.0 && distanceToCamera > cull.lod.x;
    uint vote = 0u;
    if (visible) {
        if (far) {
            vote = cull.lod.z > 0.5 ? 2u : 0u;
        } else {
            vote = cull.lod.y > 0.5 ? 1u : 0u;
        }
    }
    votes[instance] = vote;
}
