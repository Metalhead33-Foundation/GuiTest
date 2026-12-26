// GPU Hi-Z trace (direct mip-chain Texture2D): tests candidate AABBs directly against the
// coarsest fitting mip of `DepthHierarchyPass::farthestImageHandle()` without CPU depth upload.
// One thread per candidate; verdict 1 = occluded, 0 = visible/conservative.
struct HiZBounds {
    float4 minimum; // xyz low corner
    float4 maximum; // xyz high corner
};

struct HiZSettings {
    column_major float4x4 viewProjection;
    uint4 parameters; // x baseWidth, y baseHeight, z polarity (0 zero-is-near, 1 zero-is-far), w count
    uint4 flags;      // x clip range (0 zero-to-one, 1 minus-one-to-one), y levelCount, z flipV, w reserved
};

[[vk::binding(0, 0)]] Texture2D<float> farthestHierarchy : register(t0);
[[vk::binding(0, 3)]] StructuredBuffer<HiZBounds> bounds : register(t1);
[[vk::binding(1, 3)]] StructuredBuffer<HiZSettings> settings : register(t2);
[[vk::binding(2, 3)]] RWStructuredBuffer<uint> verdicts : register(u0);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const HiZSettings s = settings[0];
    const uint baseWidth = s.parameters.x;
    const uint baseHeight = s.parameters.y;
    const bool zeroIsFar = s.parameters.z != 0u;
    const bool minusOneToOne = s.flags.x != 0u;
    const uint maxLevels = max(1u, s.flags.y);
    const bool flipV = s.flags.z != 0u;
    if (id.x >= s.parameters.w || baseWidth == 0u || baseHeight == 0u) {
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
    const int left = max(0, (int)floor((minX * 0.5 + 0.5) * baseWidth));
    const int right = min((int)baseWidth, (int)ceil((maxX * 0.5 + 0.5) * baseWidth));
    const int top = max(0, (int)floor((0.5 - maxY * 0.5) * baseHeight));
    const int bottom = min((int)baseHeight, (int)ceil((0.5 - minY * 0.5) * baseHeight));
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
    const uint levelW = max(1u, baseWidth >> level);
    const uint levelH = max(1u, baseHeight >> level);
    const float minU = clamp(minX * 0.5 + 0.5, 0.0, 1.0);
    const float maxU = clamp(maxX * 0.5 + 0.5, 0.0, 1.0);
    const float rawMinV = clamp(0.5 - maxY * 0.5, 0.0, 1.0);
    const float rawMaxV = clamp(0.5 - minY * 0.5, 0.0, 1.0);
    const float minV = flipV ? (1.0 - rawMaxV) : rawMinV;
    const float maxV = flipV ? (1.0 - rawMinV) : rawMaxV;
    const uint tx0 = (uint)floor(minU * float(levelW));
    const uint tx1 = min(levelW, (uint)ceil(maxU * float(levelW)));
    const uint ty0 = (uint)floor(minV * float(levelH));
    const uint ty1 = min(levelH, (uint)ceil(maxV * float(levelH)));
    if (tx0 >= tx1 || ty0 >= ty1) {
        verdicts[id.x] = 0u;
        return;
    }
    float farthest = zeroIsFar ? 1.0 : 0.0;
    for (uint ty = ty0; ty < ty1; ++ty) {
        for (uint tx = tx0; tx < tx1; ++tx) {
            const float stored = farthestHierarchy.Load(int3(int(tx), int(ty), int(level)));
            farthest = zeroIsFar ? min(farthest, stored) : max(farthest, stored);
        }
    }
    const float kBias = 1e-4;
    const bool occluded = zeroIsFar ? (candidate < farthest - kBias)
        : (candidate > farthest + kBias);
    verdicts[id.x] = occluded ? 1u : 0u;
}
