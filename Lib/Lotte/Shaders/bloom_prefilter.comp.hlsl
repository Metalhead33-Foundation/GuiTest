// The bloom chain's bright pass (`Lotte::Gfx::bloomPrefilter`).
//
// One compute invocation per half-resolution target texel: read the linear HDR scene, keep what is
// above the threshold, and scale it by its contribution through the soft knee. Below the threshold
// the output is exactly zero - a bright pass that "almost" passes a midtone is a bloom that fogs the
// whole picture.
//
// The curve is the reference's, term for term (`Gfx::BloomPyramid`, `bloomPrefilter`), which
// `UnitTests '[bloom]'` pins on the CPU side; nothing here executes in the test suite.

#include "luminance.hlsl"

[[vk::binding(0, 0)]] Texture2D<float4> sceneTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState bloomSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer BloomConstants : register(b0) {
    float2 texelSize; // one texel of the level's source
    float threshold;
    float softKnee;
    float weight;     // the combine's weight, 0.5
    float physical; // 1 enables the luminance-normalised physical prefilter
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
    const float3 colour = max(sceneTexture.SampleLevel(bloomSampler, uv, 0).rgb, 0.0);
    const float brightness = max(colour.r, max(colour.g, colour.b));
    if (brightness <= threshold) {
        destinationImage[pixel] = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    float contribution = brightness - threshold;
    if (softKnee > 0.0) {
        float soft = brightness - threshold + softKnee;
        soft = clamp(soft, 0.0, 2.0 * softKnee);
        soft = soft * soft / (4.0 * softKnee + 1e-5);
        contribution = max(soft, contribution);
    }
    if (physical > 0.5) {
        const float luma = max(rec709Luminance(colour), 1e-4);
        destinationImage[pixel] = float4(colour * (contribution / brightness / sqrt(luma)), 1.0);
        return;
    }
    destinationImage[pixel] = float4(colour * (contribution / brightness), 1.0);
}
