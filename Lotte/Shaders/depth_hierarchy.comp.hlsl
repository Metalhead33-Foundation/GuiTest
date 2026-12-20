// Builds one level of the nearest-depth Hi-Z chain `Lotte::Gfx::DepthHierarchyPass` records:
// level 0 copies the opaque scene depth, every level above it is the minimum of its 2x2
// children - the mirror of `HierarchicalDepthBuffer`'s farthest chain (`GFX/LteOcclusion.hpp`)
// and the channel `ssr.comp` reads to skip the tiles a reflected ray passes in front of.
//
// One pipeline serves the whole chain: `sourceDepth` is the scene depth texture for level 0 and
// the hierarchy texture itself for the levels above (its previous level is read through `Load`
// at `levelInfo.z`), and the destination is the storage binding of that level's mip.
[[vk::binding(0, 0)]] Texture2D<float> sourceDepth : register(t0);
[[vk::binding(0, 1)]] cbuffer HierarchyConstants : register(b0) {
    uint4 levelInfo;  // x destination width, y destination height, z source mip, w 1 to reduce
    uint4 sourceInfo; // x source width, y source height, z/w reserved
};
[[vk::binding(0, 2)]] RWTexture2D<float> destinationMip : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 texel = dispatchId.xy;
    if (texel.x >= levelInfo.x || texel.y >= levelInfo.y) {
        return;
    }
    const int sourceMip = int(levelInfo.z);
    if (levelInfo.w == 0u) {
        // Level 0 is the depth image itself: a single texel has the same nearest and farthest.
        destinationMip[texel] = sourceDepth.Load(int3(int(texel.x), int(texel.y), sourceMip));
        return;
    }
    const uint2 sourceSize = max(sourceInfo.xy, uint2(1u, 1u));
    const uint2 last = sourceSize - 1u;
    float nearest = 1.0; // far end of a zero-is-near depth range: the identity of the minimum
    for (uint y = 0u; y < 2u; ++y) {
        for (uint x = 0u; x < 2u; ++x) {
            // Odd sizes repeat their last row/column instead of reading past it.
            const uint2 source = min(texel * 2u + uint2(x, y), last);
            nearest = min(nearest, sourceDepth.Load(int3(int(source.x), int(source.y), sourceMip)));
        }
    }
    destinationMip[texel] = nearest;
}
