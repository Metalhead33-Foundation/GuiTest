// Per-tile log-luminance histogram, the GPU twin of `Gfx::luminanceBin`/`buildExposureHistogram`.
//
// One 8x8 group builds one tile: each thread handles a `step x step` block of half-resolution
// texels (each a 2x2 box average of the source), atomic-adds the bin into a groupshared 256-bin
// histogram, and after the barrier the group writes all `bins` counts into its slot of the tile
// buffer. `step = tileEdge / 8`, so the default tile of 16 half-res texels is a 16x16 half-res
// (32x32 full-res pixel) tile per group, matching AcerolaFX's 16x16 histogram group while keeping
// the tree's 8x8 group shape.
#include "luminance.hlsl"

[[vk::binding(0, 0)]] Texture2D<float4> sourceTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState exposureSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer ExposureHistogramConstants : register(b0) {
    float4 sourceRect; // x/y one source texel, z/w source size
    float4 range;      // x minLogLuminance, y maxLogLuminance, z half-res texels per thread, w unused
    uint4 counts;      // x bins, y tilesX, z tilesY, w unused
};

[[vk::binding(0, 3)]] RWStructuredBuffer<uint> tileHistograms : register(u0);

groupshared uint sharedBins[256];

// Mirrors `Gfx::luminanceBin`: bin 0 is excluded (non-finite or non-positive luminance), bins
// 1..bins-2 are the interior log range and bin bins-1 is the outlier bin.
uint exposureBin(float3 colour, float minLog, float maxLog, uint bins) {
    const float luma = rec709Luminance(colour);
    if (!(luma > 0.0) || isinf(luma)) {
        return 0u;
    }
    const float logRange = max(maxLog - minLog, 1e-4);
    const float v = clamp((log2(max(luma, 1e-6)) - minLog) / logRange, 0.0, 1.0);
    if (v >= 1.0) {
        return bins - 1u;
    }
    return min(1u + uint(v * float(bins - 2u)), bins - 1u);
}

[numthreads(8, 8, 1)]
void main(uint3 groupId : SV_GroupID, uint3 threadId : SV_GroupThreadID) {
    const uint bins = counts.x;
    const uint tilesX = counts.y;
    const uint tileIndex = groupId.y * tilesX + groupId.x;
    const uint threadIndex = threadId.y * 8u + threadId.x;
    for (uint i = threadIndex; i < 256u; i += 64u) {
        sharedBins[i] = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    const uint step = max(uint(range.z + 0.5), 1u);
    const uint sourceWidth = max(uint(sourceRect.z + 0.5), 1u);
    const uint sourceHeight = max(uint(sourceRect.w + 0.5), 1u);
    const uint2 lastTexel = uint2(sourceWidth - 1u, sourceHeight - 1u);
    const uint2 halfSize = uint2((sourceWidth + 1u) / 2u, (sourceHeight + 1u) / 2u);
    const uint2 tileOrigin = groupId.xy * (step * 8u);
    for (uint dy = 0u; dy < step; ++dy) {
        for (uint dx = 0u; dx < step; ++dx) {
            const uint2 halfTexel = tileOrigin + threadId.xy * step + uint2(dx, dy);
            if (halfTexel.x >= halfSize.x || halfTexel.y >= halfSize.y) {
                continue;
            }
            // The four full-resolution texel centres under this half-res texel.
            const uint2 base = halfTexel * 2u;
            const float2 topLeft = (float2(min(base.x, lastTexel.x), min(base.y, lastTexel.y)) + 0.5)
                * sourceRect.xy;
            const float2 topRight = (float2(min(base.x + 1u, lastTexel.x), min(base.y, lastTexel.y)) + 0.5)
                * sourceRect.xy;
            const float2 bottomLeft = (float2(min(base.x, lastTexel.x), min(base.y + 1u, lastTexel.y)) + 0.5)
                * sourceRect.xy;
            const float2 bottomRight = (float2(min(base.x + 1u, lastTexel.x), min(base.y + 1u, lastTexel.y)) + 0.5)
                * sourceRect.xy;
            const float3 colour = 0.25 * (
                sourceTexture.SampleLevel(exposureSampler, topLeft, 0).rgb +
                sourceTexture.SampleLevel(exposureSampler, topRight, 0).rgb +
                sourceTexture.SampleLevel(exposureSampler, bottomLeft, 0).rgb +
                sourceTexture.SampleLevel(exposureSampler, bottomRight, 0).rgb);
            InterlockedAdd(sharedBins[exposureBin(colour, range.x, range.y, bins)], 1u);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    for (uint i = threadIndex; i < bins; i += 64u) {
        tileHistograms[tileIndex * bins + i] = sharedBins[i];
    }
}
