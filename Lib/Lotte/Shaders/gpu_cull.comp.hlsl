// GPU-driven instance culling: tests each world-space box against the clip volume and writes
// one indexed-indirect command per instance. The CPU reference is `Gfx::cullInstances`.
//
// The vote is `procClipBoxVisible` (`clip_volume.hlsl`), the twin of `Elv::Util::clipBoxVisible`,
// with the optional NDC margin in `parameters.z` (float bits). `parameters.w` carries an optional
// distance cull (float bits; zero disables) measured `squaredDistance(box, cameraPosition)`, the
// twin of `Elv::Util::squaredDistance(Aabb, point)`.
#include "clip_volume.hlsl"

struct CullBounds {
    float4 minimum; // xyz low corner
    float4 maximum; // xyz high corner
    uint4 draw;     // indexCount, instanceCount, firstIndex, baseVertex
};

struct CullSettings {
    column_major float4x4 viewProjection;
    uint4 parameters;   // x maxInstances, y depthZeroToOne, z ndcMargin bits, w cullDistance bits
    float4 cameraPosition; // xyz eye position, w reserved
};

[[vk::binding(0, 3)]] StructuredBuffer<CullBounds> bounds : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<CullSettings> settings : register(t1);
[[vk::binding(2, 3)]] RWStructuredBuffer<uint> visibleIndices : register(u2);
[[vk::binding(3, 3)]] RWStructuredBuffer<uint> indirectCommands : register(u3);

bool boxVisible(CullBounds box) {
    return procClipBoxVisible(settings[0].viewProjection, box.minimum.xyz, box.maximum.xyz,
        asfloat(settings[0].parameters.z));
}

bool boxWithinDistance(CullBounds box) {
    const float limit = asfloat(settings[0].parameters.w);
    if (!(limit > 0.0)) {
        return true; // distance cull disabled
    }
    const float3 camera = settings[0].cameraPosition.xyz;
    const float3 closest = clamp(camera, box.minimum.xyz, box.maximum.xyz);
    const float3 offset = camera - closest;
    return dot(offset, offset) <= limit * limit;
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint instance = id.x;
    const uint maxInstances = settings[0].parameters.x;
    if (instance >= maxInstances) {
        return;
    }
    const CullBounds box = bounds[instance];
    const uint base = instance * 5u;
    if (boxVisible(box) && boxWithinDistance(box)) {
        visibleIndices[instance] = instance;
        indirectCommands[base + 0u] = box.draw.x;
        indirectCommands[base + 1u] = box.draw.y;
        indirectCommands[base + 2u] = box.draw.z;
        indirectCommands[base + 3u] = box.draw.w;
        indirectCommands[base + 4u] = 0u;
    } else {
        visibleIndices[instance] = 0xFFFFFFFFu;
        indirectCommands[base + 0u] = 0u;
        indirectCommands[base + 1u] = 0u;
        indirectCommands[base + 2u] = 0u;
        indirectCommands[base + 3u] = 0u;
        indirectCommands[base + 4u] = 0u;
    }
}
