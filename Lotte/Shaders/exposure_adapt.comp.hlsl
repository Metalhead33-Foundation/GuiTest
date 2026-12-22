// Merge the tile histograms, reduce the weighted log average and adapt the exposure.
//
// One 256-thread group: each thread sums its bin across the tiles (one bin per thread, 4x the
// tree's 64-thread groups because the histogram has up to 256 bins), a tree reduction over
// groupshared memory folds `pixels`, the excluded bin-0 count and `bin * count`, and thread 0
// writes the 1x1 state: `r` the adapted luminance and `g` the derived exposure multiplier. The
// arithmetic mirrors `Gfx::weightedLogAverageLuminance`, `Gfx::adaptExposure` and
// `Gfx::exposureForLuminance`.
[[vk::binding(0, 0)]] Texture2D<float4> previousState : register(t0);
[[vk::binding(0, 1)]] SamplerState exposureSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer ExposureAdaptConstants : register(b0) {
    float4 range;       // x minLog, y maxLog, z delta seconds, w tau
    float4 calibration; // x targetLuminance, y exposureScale, z reset flag, w unused
    uint4 counts;       // x bins, y tileCount, z/w unused
};

[[vk::binding(0, 3)]] StructuredBuffer<uint> tileHistograms : register(t1);
[[vk::binding(0, 4)]] RWTexture2D<float4> destinationState : register(u0);

groupshared float sharedPixels[256];
groupshared float sharedWeighted[256];
groupshared float sharedExcluded[256];

[numthreads(256, 1, 1)]
void main(uint3 groupThreadId : SV_GroupThreadID) {
    const uint thread = groupThreadId.x;
    const uint bins = counts.x;
    const uint tileCount = counts.y;
    float count = 0.0;
    if (thread < bins) {
        for (uint tile = 0u; tile < tileCount; ++tile) {
            count += float(tileHistograms[tile * bins + thread]);
        }
    }
    sharedPixels[thread] = count;
    sharedWeighted[thread] = float(thread) * count;
    sharedExcluded[thread] = thread == 0u ? count : 0.0;
    GroupMemoryBarrierWithGroupSync();
    for (uint stride = 128u; stride > 0u; stride >>= 1u) {
        if (thread < stride) {
            sharedPixels[thread] += sharedPixels[thread + stride];
            sharedWeighted[thread] += sharedWeighted[thread + stride];
            sharedExcluded[thread] += sharedExcluded[thread + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (thread != 0u) {
        return;
    }
    const float pixels = sharedPixels[0];
    const float excluded = sharedExcluded[0];
    float measured = 0.0;
    if (pixels > excluded && bins > 2u) {
        const float averageBin = sharedWeighted[0] / max(pixels - excluded, 1.0);
        const float logRange = max(range.y - range.x, 1e-4);
        const float logAverage = (averageBin - 1.0) / float(bins - 2u) * logRange + range.x;
        measured = exp2(logAverage);
    }
    const float previous = previousState.SampleLevel(exposureSampler, float2(0.5, 0.5), 0).r;
    const float tau = max(range.w, 1e-4);
    float adapted = measured;
    if (calibration.z < 0.5) {
        if (range.z > 0.0) {
            const float blend = 1.0 - exp(-range.z / tau);
            adapted = previous + (measured - previous) * blend;
        } else {
            adapted = previous;
        }
    }
    adapted = max(adapted, 1e-6);
    const float target = max(calibration.x, 1e-6);
    const float scale = max(calibration.y, 0.0);
    const float exposure = scale * target / max(adapted, 1e-6);
    destinationState[uint2(0, 0)] = float4(adapted, exposure, 0.0, 1.0);
}
