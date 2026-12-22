// Builds one level of the two-channel Hi-Z chain `Lotte::Gfx::DepthHierarchyPass` records: level 0
// copies the opaque scene depth into both channels, every level above it is the minimum (nearest
// channel, `destinationMip`) and the maximum (farthest channel, `farthestMip`) of its 2x2
// children. The pair is the GPU twin of `HierarchicalDepthBuffer`'s `nearestDepth` and
// `conservativeDepth` (`GFX/LteOcclusion.hpp`): `ssr.comp` reads the nearest channel to skip the
// tiles a reflected ray passes in front of, `transmission.comp` reads the farthest channel to skip
// the tiles that cannot hide a background behind the transmissive entry plane.
//
// One pipeline serves the whole chain: `sourceDepth` is the scene depth texture for level 0 and
// the nearest chain's previous level for the levels above, `sourceFarthest` the farthest chain's
// previous level (each channel reduces its own children - a maximum of per-cell minima is not a
// maximum), read through `Load` at `levelInfo.z`, and the destinations are the storage bindings
// of that level's mip in each image.
[[vk::binding(0, 0)]] Texture2D<float> sourceDepth : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> sourceFarthest : register(t1);
[[vk::binding(0, 1)]] cbuffer HierarchyConstants : register(b0) {
    uint4 levelInfo;  // x destination width, y destination height, z source mip, w 1 to reduce
    uint4 sourceInfo; // x source width, y source height, z/w reserved
};
[[vk::binding(0, 2)]] RWTexture2D<float> destinationMip : register(u0);
[[vk::binding(1, 2)]] RWTexture2D<float> farthestMip : register(u1);

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 texel = dispatchId.xy;
    if (texel.x >= levelInfo.x || texel.y >= levelInfo.y) {
        return;
    }
    const int sourceMip = int(levelInfo.z);
    if (levelInfo.w == 0u) {
        // Level 0 is the depth image itself: a single texel has the same nearest and farthest.
        const float depth = sourceDepth.Load(int3(int(texel.x), int(texel.y), sourceMip));
        destinationMip[texel] = depth;
        farthestMip[texel] = depth;
        return;
    }
    const uint2 sourceSize = max(sourceInfo.xy, uint2(1u, 1u));
    const uint2 last = sourceSize - 1u;
    float nearest = 1.0; // far end of a zero-is-near depth range: the identity of the minimum
    float farthest = 0.0; // near end: the identity of the maximum
    for (uint y = 0u; y < 2u; ++y) {
        for (uint x = 0u; x < 2u; ++x) {
            // Odd sizes repeat their last row/column instead of reading past it.
            const uint2 source = min(texel * 2u + uint2(x, y), last);
            const int3 at = int3(int(source.x), int(source.y), sourceMip);
            nearest = min(nearest, sourceDepth.Load(at));
            farthest = max(farthest, sourceFarthest.Load(at));
        }
    }
    destinationMip[texel] = nearest;
    farthestMip[texel] = farthest;
}
