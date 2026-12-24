// Screen-space velocity producer: the input texture of `Gfx::MotionBlurPass`. Mirrors
// `Lotte::Gfx::screenVelocity` (`GFX/LteScreenSpace.hpp`): reconstruct the world position from
// depth, reproject it with the previous view-projection and write `currentUv - previousUv` in
// the uv units `motion_blur.comp.hlsl` adds to its sample coordinate. A far-plane pixel (no
// geometry) writes zero; the first frame (no previous view-projection) is not recorded.
#include "reprojection_common.hlsl"

[[vk::binding(0, 0)]] Texture2D<float> sceneDepth : register(t0);
[[vk::binding(0, 1)]] SamplerState velocitySampler : register(s0);

[[vk::binding(0, 2)]] cbuffer VelocityConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    column_major float4x4 previousViewProjection;
    float4 texelSize; // x/y one texel, z y-up flag, w reserved
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(round(1.0 / max(texelSize.xy, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * texelSize.x, 1.0 - (pixel.y + 0.5) * texelSize.y);
    // The same top-left conversion the TAA resolve uses (`texelSize.z` is the y-up flag).
    const float2 topLeftUv = texelSize.z > 0.5 ? uv0 : float2(uv0.x, 1.0 - uv0.y);
    const float2 sampleUv = reprojectionSampleUv(topLeftUv, texelSize.z);
    const float depth = sceneDepth.SampleLevel(velocitySampler, sampleUv, 0);
    float2 velocity = float2(0.0, 0.0);
    if (depth < 1.0) {
        const float3 world = reprojectionWorldAt(topLeftUv, depth, inverseViewProjection);
        const float4 previousClip = mul(previousViewProjection, float4(world, 1.0));
        if (previousClip.w > 1e-5) {
            const float3 ndc = previousClip.xyz / previousClip.w;
            const float2 previousTopLeft = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
            velocity = sampleUv - reprojectionSampleUv(previousTopLeft, texelSize.z);
        }
    }
    destinationImage[pixel] = float4(velocity, 0.0, 1.0);
}
