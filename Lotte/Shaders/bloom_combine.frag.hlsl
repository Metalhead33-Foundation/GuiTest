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
    float pad2; // 32 bytes, matching Gfx::BloomUniforms
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(VsOutput input) : SV_Target {
    // v flipped, like every fullscreen pass: the final combine is also the copy of the scene that
    // the tonemap reads, so an unflipped sample here turned the whole frame upside down on Vulkan.
    const float2 uv = float2(input.uv.x, 1.0 - input.uv.y);
    const float3 current = levelTexture.SampleLevel(bloomSampler, uv, 0).rgb;
    const float3 accumulated = accumulatedTexture.SampleLevel(bloomSampler, uv, 0).rgb;
    return float4(current * (1.0 - weight) + accumulated * weight, 1.0);
}
