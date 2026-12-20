// One step of the bloom combine walk: the level plus the upsampled accumulator.
//
// The accumulator texture is sampled through the same bilinear, clamp-to-edge sampler the downsample
// uses, so the upsample *is* the normalised tent the CPU reference performs; the mix weight is the
// block's `weight` (0.5), which makes the pair convex and the integral level-count independent.

[[vk::binding(0, 0)]] Texture2D<float4> levelTexture : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> accumulatedTexture : register(t1);
[[vk::binding(0, 1)]] SamplerState bloomSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer BloomConstants : register(b0) {
    float2 texelSize;
    float threshold;
    float softKnee;
    float weight;
    float pad0;
    float pad1;
    float pad2;
    float4 targetRect; // x/y one destination texel, z/w destination size (48 bytes)
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(targetRect.z + 0.5, targetRect.w + 0.5);
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * targetRect.x, 1.0 - (pixel.y + 0.5) * targetRect.y);
    const float2 uv = float2(uv0.x, 1.0 - uv0.y);
    const float3 current = levelTexture.SampleLevel(bloomSampler, uv, 0).rgb;
    const float3 accumulated = accumulatedTexture.SampleLevel(bloomSampler, uv, 0).rgb;
    destinationImage[pixel] = float4(current * (1.0 - weight) + accumulated * weight, 1.0);
}
