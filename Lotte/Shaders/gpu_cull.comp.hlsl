// GPU-driven instance culling: tests each world-space box against the clip volume and writes
// one indexed-indirect command per instance. The CPU reference is `Gfx::cullInstances`.
struct CullBounds {
    float4 minimum; // xyz low corner
    float4 maximum; // xyz high corner
    uint4 draw;     // indexCount, instanceCount, firstIndex, baseVertex
};

struct CullSettings {
    column_major float4x4 viewProjection;
    uint4 parameters; // x maxInstances, y depthZeroToOne, z/w reserved
};

[[vk::binding(0, 3)]] StructuredBuffer<CullBounds> bounds : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<CullSettings> settings : register(t1);
[[vk::binding(2, 3)]] RWStructuredBuffer<uint> visibleIndices : register(u2);
[[vk::binding(3, 3)]] RWStructuredBuffer<uint> indirectCommands : register(u3);

bool boxVisible(CullBounds box) {
    bool anyInside = false;
    bool outsideLeft = true;
    bool outsideRight = true;
    bool outsideBottom = true;
    bool outsideTop = true;
    bool outsideNear = true;
    bool outsideFar = true;
    for (uint corner = 0u; corner < 8u; ++corner) {
        const float3 position = float3(
            (corner & 1u) != 0u ? box.maximum.x : box.minimum.x,
            (corner & 2u) != 0u ? box.maximum.y : box.minimum.y,
            (corner & 4u) != 0u ? box.maximum.z : box.minimum.z);
        const float4 clip = mul(settings[0].viewProjection, float4(position, 1.0));
        if (clip.w <= 1e-6) {
            return true; // behind or on the eye plane: conservative keep
        }
        outsideLeft = outsideLeft && clip.x < -clip.w;
        outsideRight = outsideRight && clip.x > clip.w;
        outsideBottom = outsideBottom && clip.y < -clip.w;
        outsideTop = outsideTop && clip.y > clip.w;
        outsideNear = outsideNear && clip.z < 0.0;
        outsideFar = outsideFar && clip.z > clip.w;
        if (!outsideLeft && !outsideRight && !outsideBottom && !outsideTop
            && !outsideNear && !outsideFar) {
            anyInside = true;
        }
    }
    return anyInside || !(outsideLeft || outsideRight || outsideBottom || outsideTop
        || outsideNear || outsideFar);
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
    if (boxVisible(box)) {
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
