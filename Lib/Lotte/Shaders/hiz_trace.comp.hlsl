// GPU Hi-Z trace (packed mip-chain storage buffer): a conservative box test against a
// window-space farthest-depth pyramid, mirroring `Gfx::traceHiZ`. One thread per candidate;
// verdict 1 = occluded, 0 = visible/conservative.
//
// `flags.y` carries the packed mip-level count (0 or 1 means level 0 only). Levels are laid out
// sequentially, each with dimensions `max(1, width >> l)` by `max(1, height >> l)`.
struct HiZBounds {
    float4 minimum; // xyz low corner
    float4 maximum; // xyz high corner
};

struct HiZSettings {
    column_major float4x4 viewProjection;
    uint4 parameters; // x width, y height, z polarity (0 zero-is-near, 1 zero-is-far), w count
    uint4 flags;      // x clip range (0 zero-to-one, 1 minus-one-to-one), y mip levels, z/w reserved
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
    const uint maxLevels = max(1u, s.flags.y);
    if (id.x >= s.parameters.w || width == 0u || height == 0u) {
        return;
    }
    const HiZBounds box = bounds[id.x];
    if (any(box.minimum.xyz > box.maximum.xyz)) {
        verdicts[id.x] = 0u;
        return;
    }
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
    const uint rectW = uint(right - left);
    const uint rectH = uint(bottom - top);
    uint level = 0u;
    while (level + 1u < maxLevels && ((rectW >> (level + 1u)) >= 1u)
        && ((rectH >> (level + 1u)) >= 1u)) {
        ++level;
    }
    uint mipOffset = 0u;
    for (uint l = 0u; l < level; ++l) {
        mipOffset += max(1u, width >> l) * max(1u, height >> l);
    }
    const uint levelW = max(1u, width >> level);
    const uint levelH = max(1u, height >> level);
    const uint scale = 1u << level;
    const uint tx0 = uint(left) >> level;
    const uint tx1 = min(levelW, (uint(right) + scale - 1u) >> level);
    const uint ty0 = uint(top) >> level;
    const uint ty1 = min(levelH, (uint(bottom) + scale - 1u) >> level);
    float farthest = zeroIsFar ? 1.0 : 0.0;
    for (uint ty = ty0; ty < ty1; ++ty) {
        for (uint tx = tx0; tx < tx1; ++tx) {
            const float stored = depthImage[mipOffset + ty * levelW + tx];
            farthest = zeroIsFar ? min(farthest, stored) : max(farthest, stored);
        }
    }
    const bool occluded = zeroIsFar ? candidate < farthest : candidate > farthest;
    verdicts[id.x] = occluded ? 1u : 0u;
}
