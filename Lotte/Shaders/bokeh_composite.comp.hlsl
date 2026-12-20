// Bokeh composite: far field first, near field on top, the CPU reference's order.
//
// The far gather is resampled with a four-tap CoC-difference weight so a sharp far plane does not
// bleed across the blurred edge; the near field is composited after it and wins where it is active.
[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> cocTexture : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> nearTexture : register(t2);
[[vk::binding(3, 0)]] Texture2D<float4> farTexture : register(t3);
[[vk::binding(0, 1)]] SamplerState bokehSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer BokehConstants : register(b0) {
    float4 lens;          // x focusDistance, y focusRange, z aperture, w focalLength
    float4 cocLimits;     // x maxCoC, y maxSamples, z shape, w rotationDegrees
    float4 karis;         // x exponent, y bias, z nearField, w farField
    float4 fill;          // x fillRadius, y blurRadius, z mode, w direction
    float4 fieldAndDepth; // x field, y nearPlane, z farPlane, w skyAtInfinity
    float4 targetRect;    // x/y one destination texel, z/w destination size
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(targetRect.z + 0.5, targetRect.w + 0.5);
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv = (float2(pixel) + 0.5) * targetRect.xy;
    const float3 centre = sceneColour.SampleLevel(bokehSampler, uv, 0).rgb;
    const float2 coc = cocTexture.SampleLevel(bokehSampler, uv, 0).rg;
    const float3 nearColour = nearTexture.SampleLevel(bokehSampler, uv, 0).rgb;
    const float2 taps[4] = {
        float2(-0.5, -0.5),
        float2(0.5, -0.5),
        float2(-0.5, 0.5),
        float2(0.5, 0.5)
    };
    float3 farSum = float3(0.0, 0.0, 0.0);
    float farWeight = 0.0;
    for (int i = 0; i < 4; ++i) {
        const float2 sampleUv = clamp(uv + taps[i] * targetRect.xy,
            float2(0.0, 0.0), float2(1.0, 1.0));
        const float sampleCoc = cocTexture.SampleLevel(bokehSampler, sampleUv, 0).g;
        const float weight = saturate(1.0 - abs(sampleCoc - coc.g) * 4.0) + 1e-4;
        farSum += farTexture.SampleLevel(bokehSampler, sampleUv, 0).rgb * weight;
        farWeight += weight;
    }
    const float3 farColour = farSum / max(farWeight, 1e-5);
    float3 result = centre;
    result = lerp(result, farColour, saturate(coc.g) * karis.w);
    result = lerp(result, nearColour, saturate(coc.r) * karis.z);
    destinationImage[pixel] = float4(result, 1.0);
}
