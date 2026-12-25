// Moment-based OIT resolve, mirroring `Material::resolveMomentTransmittance`.
//
// Three inputs: the opaque background, the accumulation target (`rgb` the sum of
// `colour * alpha * T_before`, `a` the sum of the weights) and the moment target (`r` is `b0`,
// the total absorbance). The result is `(accumulated.rgb + background * exp(-b0)) / (a + exp(-b0))`
// - the energy renormalisation of the weighted-blended tier, which is the identity when the
// moments are exact.
[[vk::binding(0, 0)]] Texture2D<float4> backgroundTexture : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> accumulationTexture : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> momentTexture : register(t2);
[[vk::binding(0, 1)]] SamplerState wboitSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer WboitConstants : register(b0) {
    float flipV;
    float targetTexelX;
    float targetTexelY;
    float layerCount; // 16 bytes, matching WboitPass::Uniforms
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const float2 targetTexel = float2(targetTexelX, targetTexelY);
    const uint2 targetSize = uint2(round(1.0 / max(targetTexel, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * targetTexel.x, 1.0 - (pixel.y + 0.5) * targetTexel.y);
    const float2 uv = flipV > 0.5 ? float2(uv0.x, 1.0 - uv0.y) : uv0;
    const float4 background = backgroundTexture.SampleLevel(wboitSampler, uv, 0);
    const float4 accumulated = accumulationTexture.SampleLevel(wboitSampler, uv, 0);
    const float total = exp(-max(momentTexture.SampleLevel(wboitSampler, uv, 0).r, 0.0));
    const float denominator = accumulated.a + total;
    const float3 colour = denominator > 1e-6
        ? (accumulated.rgb + background.rgb * total) / denominator
        : background.rgb;
    destinationImage[pixel] = float4(colour, 1.0);
}
