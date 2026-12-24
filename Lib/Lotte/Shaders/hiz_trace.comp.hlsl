// GPU Hi-Z trace: a conservative box test against a window-space depth image, mirroring
// `Gfx::traceHiZ`. One thread per candidate; verdict 1 = occluded, 0 = visible/conservative.
struct HiZBounds {
    float4 minimum; // xyz low corner
    float4 maximum; // xyz high corner
};

struct HiZSettings {
    column_major float4x4 viewProjection;
    uint4 parameters; // x width, y height, z polarity (0 zero-is-near, 1 zero-is-far), w count
    uint4 flags;      // x clip range (0 zero-to-one, 1 minus-one-to-one)
};

[[vk::binding(0, 3)]] StructuredBuffer<float> depthImage : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<HiZBounds> bounds : register(t1);
[[vk::binding(2, 3)]] StructuredBuffer<HiZSettings> settings : register(t2);
[[vk::binding(3, 3)]] RWStructuredBuffer<uint> verdicts : register(u3);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const HiZSettings s = settings[0];
    const uint width = s.parameters.x;
    const uint height = s.parameters.y;
    const bool zeroIsFar = s.parameters.z != 0u;
    const bool minusOneToOne = s.flags.x != 0u;
    if (id.x >= s.parameters.w || width == 0u || height == 0u) {
        return;
    }
    const HiZBounds box = bounds[id.x];
    float minX = 1e30;
    float minY = 1e30;
    float minZ = 1e30;
    float maxX = -1e30;
    float maxY = -1e30;
    float maxZ = -1e30;
    for (uint corner = 0u; corner < 8u; ++corner) {
        const float3 position = float3(
            (corner & 1u) != 0u ? box.maximum.x : box.minimum.x,
            (corner & 2u) != 0u ? box.maximum.y : box.minimum.y,
            (corner & 4u) != 0u ? box.maximum.z : box.minimum.z);
        const float4 clip = mul(s.viewProjection, float4(position, 1.0));
        if (!(clip.w > 1e-6)) {
            verdicts[id.x] = 0u;
            return;
        }
        const float3 ndc = clip.xyz / clip.w;
        minX = min(minX, ndc.x);
        maxX = max(maxX, ndc.x);
        minY = min(minY, ndc.y);
        maxY = max(maxY, ndc.y);
        minZ = min(minZ, ndc.z);
        maxZ = max(maxZ, ndc.z);
    }
    const float depthA = minusOneToOne ? minZ * 0.5 + 0.5 : minZ;
    const float depthB = minusOneToOne ? maxZ * 0.5 + 0.5 : maxZ;
    const float candidate = zeroIsFar ? max(depthA, depthB) : min(depthA, depthB);
    const int left = max(0, (int)floor((minX * 0.5 + 0.5) * width));
    const int right = min((int)width, (int)ceil((maxX * 0.5 + 0.5) * width));
    const int top = max(0, (int)floor((0.5 - maxY * 0.5) * height));
    const int bottom = min((int)height, (int)ceil((0.5 - minY * 0.5) * height));
    if (left >= right || top >= bottom) {
        verdicts[id.x] = 0u;
        return;
    }
    float farthest = zeroIsFar ? 1.0 : 0.0;
    for (int y = top; y < bottom; ++y) {
        for (int x = left; x < right; ++x) {
            const float stored = depthImage[(uint)y * width + (uint)x];
            farthest = zeroIsFar ? min(farthest, stored) : max(farthest, stored);
        }
    }
    const bool occluded = zeroIsFar ? candidate < farthest : candidate > farthest;
    verdicts[id.x] = occluded ? 1u : 0u;
}
