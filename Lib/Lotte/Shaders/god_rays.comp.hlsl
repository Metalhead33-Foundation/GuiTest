// Screen-space god rays (`Gfx::GodRaysPass`, `GFX/LteGodRays.hpp`): a radial bright pass from
// each pixel toward the projected light, added to the scene. The CPU twin is `sampleGodRay`.
#include "procedural_noise.hlsl"

[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(0, 1)]] SamplerState shaftSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer GodRayConstants : register(b0) {
    float4 shaft;        // xy light uv, z samples, w density
    float4 decayWeight;  // x decay, y weight, z intensity, w threshold
    float4 texelSize;    // x/y one texel, z aspect, w flipV
    float4 tint;         // rgb light colour, a light radius
};

[[vk::binding(0, 3)]] RWTexture2D<float4> destinationImage : register(u0);

float3 sampleShaft(float2 uv) {
    const uint count = min(max(uint(shaft.z + 0.5), 1u), 64u);
    const float density = clamp(shaft.w, 0.0, 4.0);
    const float decay = clamp(decayWeight.x, 0.0, 1.0);
    const float threshold = max(decayWeight.w, 0.0);
    const float2 light = clamp(shaft.xy, float2(0.0, 0.0), float2(1.0, 1.0));
    float3 sum = float3(0.0, 0.0, 0.0);
    float weight = 1.0;
    for (uint i = 0u; i < count; ++i) {
        const float t = (float(i) + 0.5) / float(count);
        const float2 position = lerp(uv, light, saturate(t * density));
        const float3 colour = sceneColour.SampleLevel(shaftSampler, position, 0.0).rgb;
        const float luminance = dot(colour, float3(0.2126, 0.7152, 0.0722));
        const float bright = luminance > 1e-5 ? max(luminance - threshold, 0.0) / luminance : 0.0;
        sum += colour * (bright * weight);
        weight *= decay;
    }
    const float radius = max(tint.a, 0.0);
    if (radius > 0.0) {
        sum *= 1.0 - saturate(length(uv - light) / radius);
    }
    return sum * (decayWeight.y / float(count)) * decayWeight.z * tint.rgb;
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(round(1.0 / max(texelSize.xy, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    float2 uv = float2((pixel.x + 0.5) * texelSize.x, 1.0 - (pixel.y + 0.5) * texelSize.y);
    if (texelSize.w > 0.0) {
        uv.y = 1.0 - uv.y;
    }
    const float3 scene = sceneColour.SampleLevel(shaftSampler, uv, 0.0).rgb;
    destinationImage[pixel] = float4(scene + sampleShaft(uv), 1.0);
}
